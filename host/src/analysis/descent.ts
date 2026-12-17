import type { DepthPoint, DepthSeries, SensorSnapshot } from '../api.ts';
import { correctMag } from './calibration.ts';
import { mapVector, validateMap } from './engine.ts';
import { DEG, compass, euler, gyroStep, norm, qEuler, qmul, rotate, slerp, unit } from './math.ts';
import type { AnalysisResult, AxisMap, Calibration, Vec3 } from './types.ts';

export interface DescentPose {
  timeS: number;
  q: [number, number, number, number];
  rollDeg: number;
  pitchDeg: number;
  yawDeg: number;
  headingCwDeg: number;
  depthM: number | null;
  pressurePa: number | null;
  temperatureC: number | null;
  segment: number;
  accUsed: boolean;
  magUsed: boolean;
}

export interface LiveTrackerOptions {
  imuMap: AxisMap;
  magMap: AxisMap;
  calibration: Calibration | null;
  gyroBias: Vec3;
  density: number;
  surfacePaOverride?: number | null;
  useMagnetometer: boolean;
  tau?: number;
}

export interface LivePose extends DescentPose {
  sensorOk: { imu: boolean; mag: boolean; pressure: boolean };
  simulated: boolean;
  warnings: string[];
}

/** Converts an NWU (North-West-Up) vector into NED (North-East-Down, +Z = depth downward). */
export function nwuToNed(v: number[]): Vec3 {
  return [v[0] || 0, -v[1] || 0, -v[2] || 0];
}

/** Rotates a unified body-frame vector by body->NWU quaternion q, then maps into NED (+Z downward). */
export function bodyToNed(q: number[], vBody: Vec3): Vec3 {
  return nwuToNed(rotate(q, vBody));
}

/** Synthesizes a smooth depth curve for the built-in synthetic demo (surface spin 0-20s, dive 20-30s). */
export function demoDepthSeries(density = 997): DepthSeries {
  const points: DepthPoint[] = [];
  const surfacePa = 101325;
  for (let i = 0; i <= 600; i++) {
    const t = i * 0.05;
    const depthM = t <= 20 ? 0 : 4.6 * (0.5 - 0.5 * Math.cos(Math.PI * Math.min(1, (t - 20) / 9.8)));
    points.push({
      time: t,
      depthM,
      pressurePa: surfacePa + depthM * density * 9.80665,
      temperatureC: 21.5 - depthM * 0.15,
    });
  }
  return { session: 1, density, surfacePa, points, invalidTime: 0, invalidPressure: 0 };
}

export function sampleDepthAtTime(
  depth: DepthSeries | null,
  timeS: number,
  maxGap = 2.5,
): { depthM: number | null; pressurePa: number | null; temperatureC: number | null } {
  const points = depth?.points;
  if (!points || !points.length || !Number.isFinite(timeS)) {
    return { depthM: null, pressurePa: null, temperatureC: null };
  }
  if (timeS <= points[0].time) {
    return points[0].time - timeS <= maxGap
      ? { depthM: points[0].depthM, pressurePa: points[0].pressurePa, temperatureC: points[0].temperatureC }
      : { depthM: null, pressurePa: null, temperatureC: null };
  }
  const last = points[points.length - 1];
  if (timeS >= last.time) {
    return timeS - last.time <= maxGap
      ? { depthM: last.depthM, pressurePa: last.pressurePa, temperatureC: last.temperatureC }
      : { depthM: null, pressurePa: null, temperatureC: null };
  }
  let lo = 0;
  let hi = points.length - 1;
  while (hi - lo > 1) {
    const mid = (lo + hi) >> 1;
    if (points[mid].time <= timeS) lo = mid;
    else hi = mid;
  }
  const a = points[lo];
  const b = points[hi];
  if (b.time - a.time > maxGap * 2) {
    const near = timeS - a.time <= b.time - timeS ? a : b;
    return Math.abs(timeS - near.time) <= maxGap
      ? { depthM: near.depthM, pressurePa: near.pressurePa, temperatureC: near.temperatureC }
      : { depthM: null, pressurePa: null, temperatureC: null };
  }
  const span = b.time - a.time;
  const f = span > 1e-9 ? (timeS - a.time) / span : 0;
  return {
    depthM: a.depthM + (b.depthM - a.depthM) * f,
    pressurePa: a.pressurePa + (b.pressurePa - a.pressurePa) * f,
    temperatureC: a.temperatureC + (b.temperatureC - a.temperatureC) * f,
  };
}

export function resultTimeBounds(result: AnalysisResult | null): { start: number; end: number; count: number } {
  if (!result || !result.rows.length) return { start: 0, end: 0, count: 0 };
  const stride = result.columns.length;
  const count = Math.floor(result.rows.length / stride);
  if (!count) return { start: 0, end: 0, count: 0 };
  return {
    start: result.rows[0],
    end: result.rows[(count - 1) * stride],
    count,
  };
}

export function maxDepthInRange(depth: DepthSeries | null, from: number, to: number): number {
  if (!depth?.points.length) return 0;
  let peak = 0;
  for (const p of depth.points) {
    if (p.time >= from - 1e-6 && p.time <= to + 1e-6 && Number.isFinite(p.depthM)) {
      if (p.depthM > peak) peak = p.depthM;
    }
  }
  return peak;
}

export function samplePoseAtTime(
  result: AnalysisResult,
  depth: DepthSeries | null,
  timeS: number,
): DescentPose | null {
  const stride = result.columns.length;
  const count = Math.floor(result.rows.length / stride);
  if (!count) return null;
  const rowAt = (index: number) => index * stride;
  const t0 = result.rows[0];
  const tLast = result.rows[rowAt(count - 1)];
  const clamped = Math.max(t0, Math.min(tLast, Number.isFinite(timeS) ? timeS : t0));

  let lo = 0;
  let hi = count - 1;
  while (hi - lo > 1) {
    const mid = (lo + hi) >> 1;
    if (result.rows[rowAt(mid)] <= clamped) lo = mid;
    else hi = mid;
  }

  const o0 = rowAt(lo);
  const o1 = rowAt(hi);
  const ta = result.rows[o0];
  const tb = result.rows[o1];
  const seg0 = result.rows[o0 + 24];
  const seg1 = result.rows[o1 + 24];
  const q0 = [result.rows[o0 + 26], result.rows[o0 + 27], result.rows[o0 + 28], result.rows[o0 + 29]];
  const q1 = [result.rows[o1 + 26], result.rows[o1 + 27], result.rows[o1 + 28], result.rows[o1 + 29]];

  let q: number[];
  let segment = seg0;
  let accUsed = result.rows[o0 + 22] > 0.5;
  let magUsed = result.rows[o0 + 23] > 0.5;
  if (lo === hi || tb - ta <= 1e-9) {
    q = unit(q0);
  } else if (seg0 === seg1) {
    const f = Math.max(0, Math.min(1, (clamped - ta) / (tb - ta)));
    q = unit(slerp(q0, q1, f));
    if (f >= 0.5) {
      accUsed = result.rows[o1 + 22] > 0.5;
      magUsed = result.rows[o1 + 23] > 0.5;
    }
  } else {
    const useSecond = clamped - ta > tb - clamped;
    const o = useSecond ? o1 : o0;
    q = unit(useSecond ? q1 : q0);
    segment = useSecond ? seg1 : seg0;
    accUsed = result.rows[o + 22] > 0.5;
    magUsed = result.rows[o + 23] > 0.5;
  }

  const angles = euler(q);
  const rollDeg = angles[0] / DEG;
  const pitchDeg = angles[1] / DEG;
  const yawDeg = angles[2] / DEG;
  const headingCwDeg = ((-yawDeg) % 360 + 360) % 360;
  const depthSample = sampleDepthAtTime(depth, clamped);
  return {
    timeS: clamped,
    q: [q[0], q[1], q[2], q[3]],
    rollDeg,
    pitchDeg,
    yawDeg,
    headingCwDeg,
    depthM: depthSample.depthM,
    pressurePa: depthSample.pressurePa,
    temperatureC: depthSample.temperatureC,
    segment,
    accUsed,
    magUsed,
  };
}

export class LiveAttitudeTracker {
  private q: number[] | null = null;
  private lastMs: number | null = null;
  private startMs: number | null = null;

  reset() {
    this.q = null;
    this.lastMs = null;
    this.startMs = null;
  }

  update(snapshot: SensorSnapshot, nowMs: number, options: LiveTrackerOptions): LivePose {
    if (this.startMs === null) this.startMs = nowMs;
    const dt = this.lastMs === null ? 0 : Math.max(0, (nowMs - this.lastMs) / 1000);
    this.lastMs = nowMs;

    const warnings: string[] = [];
    const imuOk = snapshot.initImu === 0 && snapshot.readAcc === 0 && snapshot.readGyro === 0;
    const magOk = snapshot.initMag === 0 && snapshot.readMag === 0;
    const pressureOk = snapshot.initPressure === 0 && snapshot.pressurePa > 0;
    if (snapshot.simulated) warnings.push('联机模拟传感器数据，仅用于演示实时 3D 姿态与深度显示。');
    if (!imuOk) warnings.push('IMU 初始化或读取异常，实时姿态暂不可靠。');
    if (!pressureOk) warnings.push('压力传感器不可用或读数无效，无法实时计算下水深度。');

    let imuMapValid = true;
    let magMapValid = true;
    try {
      validateMap(options.imuMap, true);
    } catch {
      imuMapValid = false;
      warnings.push('IMU 轴映射无效，实时姿态已暂停更新。');
    }
    try {
      validateMap(options.magMap, false);
    } catch {
      magMapValid = false;
      warnings.push('地磁轴映射无效，已忽略地磁航向。');
    }

    let accUsed = false;
    let magUsed = false;
    if (imuOk && imuMapValid) {
      const acc = mapVector(snapshot.accG, options.imuMap);
      const gyro = mapVector(snapshot.gyroDps, options.imuMap);
      const omega = gyro.map((v, i) => (v - (options.gyroBias[i] ?? 0)) * DEG);
      const an = norm(acc);
      const accValid = acc.every(Number.isFinite) && Math.abs(an - 1) <= 0.3;

      let mag: Vec3 | null = null;
      let magValid = false;
      if (options.useMagnetometer && magOk && magMapValid) {
        const corrected = correctMag(snapshot.magUt, options.calibration);
        mag = mapVector(corrected, options.magMap);
        const mn = norm(mag);
        magValid = mag.every(Number.isFinite) && mn > 1;
        if (!options.calibration && !snapshot.simulated) {
          warnings.push('实时地磁未应用硬/软铁校准，偏航角仅供参考。');
        }
      }

      if (!this.q) {
        if (accValid && magValid && mag) {
          this.q = unit(qEuler(...compass(acc, mag)));
          accUsed = true;
          magUsed = true;
        } else if (accValid) {
          const roll = Math.atan2(acc[1], acc[2]);
          const pitch = Math.atan2(-acc[0], Math.hypot(acc[1], acc[2]));
          this.q = unit(qEuler(roll, pitch, 0));
          accUsed = true;
        }
      } else {
        if (dt > 0 && dt <= 0.6 && omega.every(Number.isFinite)) {
          this.q = unit(qmul(this.q, gyroStep(omega, dt)));
        }
        if (accValid) {
          const currentYaw = euler(this.q)[2];
          let targetAngles: Vec3;
          if (magValid && mag) {
            targetAngles = compass(acc, mag, currentYaw);
            magUsed = true;
          } else {
            targetAngles = [
              Math.atan2(acc[1], acc[2]),
              Math.atan2(-acc[0], Math.hypot(acc[1], acc[2])),
              currentYaw,
            ];
          }
          const tau = Math.max(0.05, options.tau ?? 0.25);
          const weight = dt > 0 ? 1 - Math.exp(-Math.min(dt, 0.5) / tau) : 0.35;
          this.q = unit(slerp(this.q, qEuler(...targetAngles), weight));
          accUsed = true;
        }
      }
    }

    const q = this.q ? unit(this.q) : [1, 0, 0, 0];
    const angles = euler(q);
    const rollDeg = angles[0] / DEG;
    const pitchDeg = angles[1] / DEG;
    const yawDeg = angles[2] / DEG;
    const headingCwDeg = ((-yawDeg) % 360 + 360) % 360;
    const density = Number.isFinite(options.density) && options.density > 0 ? options.density : 997;
    const surfacePa = options.surfacePaOverride ?? snapshot.surfacePa;
    const depthM = pressureOk ? (snapshot.pressurePa - surfacePa) / (density * 9.80665) : null;

    return {
      timeS: (nowMs - this.startMs) / 1000,
      q: [q[0], q[1], q[2], q[3]],
      rollDeg,
      pitchDeg,
      yawDeg,
      headingCwDeg,
      depthM,
      pressurePa: pressureOk ? snapshot.pressurePa : null,
      temperatureC: pressureOk ? snapshot.temperatureC : null,
      segment: 1,
      accUsed,
      magUsed,
      sensorOk: { imu: imuOk, mag: magOk, pressure: pressureOk },
      simulated: snapshot.simulated,
      warnings,
    };
  }
}
