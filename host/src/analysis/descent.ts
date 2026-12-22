import type { DepthPoint, DepthSeries, SensorSnapshot } from '../api.ts';
import { correctMag } from './calibration.ts';
import { mapVector, validateMap } from './engine.ts';
import { DEG, compass, dot, euler, gyroStep, inverseRotate, norm, qEuler, qmul, rotate, slerp, unit } from './math.ts';
import type { AnalysisResult, AxisMap, Calibration, Vec3 } from './types.ts';

export interface AttitudeCalibration {
  /** Mounting/level alignment quaternion (model -> sensor body). Right-multiplied onto q_raw. */
  mountQ: [number, number, number, number];
  /** World-Z yaw zeroing quaternion. Left-multiplied onto q_raw * mountQ. */
  yawOffsetQ: [number, number, number, number];
  /** Whether yaw was zeroed in addition to roll/pitch leveling. */
  zeroYaw: boolean;
  /** Initial sensor roll/pitch tilt in degrees before calibration. */
  mountRollDeg: number;
  mountPitchDeg: number;
  /** Initial leveled yaw angle in degrees zeroed out (0 if zeroYaw is false). */
  yawOffsetDeg: number;
  /** Optional static gyro bias estimated in unified body frame (deg/s). */
  gyroBias?: Vec3;
  /** Number of static frames averaged (0 for instant pose tare). */
  samples: number;
  /** Calibration mode label. */
  mode: 'static-live' | 'pose-tare';
}

export interface StaticCalibrationOptions {
  imuMap: AxisMap;
  magMap: AxisMap;
  calibration: Calibration | null;
  useMagnetometer: boolean;
  zeroYaw: boolean;
}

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

/** Shortest-arc unit quaternion rotating vector `from` onto vector `to`. */
export function qFromTwoVectors(from: Vec3, to: Vec3): [number, number, number, number] {
  const a = unit(from);
  const b = unit(to);
  const d = dot(a, b);
  if (d > 0.999999999) return [1, 0, 0, 0];
  if (d < -0.999999999) {
    const ref: Vec3 = Math.abs(a[0]) < 0.9 ? [1, 0, 0] : [0, 1, 0];
    const axis = unit([
      a[1] * ref[2] - a[2] * ref[1],
      a[2] * ref[0] - a[0] * ref[2],
      a[0] * ref[1] - a[1] * ref[0],
    ]);
    return [0, axis[0], axis[1], axis[2]];
  }
  const q = unit([
    1 + d,
    a[1] * b[2] - a[2] * b[1],
    a[2] * b[0] - a[0] * b[2],
    a[0] * b[1] - a[1] * b[0],
  ]);
  return [q[0], q[1], q[2], q[3]];
}

/**
 * Computes a physically consistent SO(3) attitude alignment from a reference quaternion `qRaw`:
 *   q_aligned = yawOffsetQ * qRaw * mountQ
 * Right-multiplying `mountQ` levels the sensor mounting tilt relative to gravity without
 * introducing roll/pitch wobble during horizontal yaw rotations; left-multiplying `yawOffsetQ`
 * optionally zeroes the world-Z heading.
 */
export function computePoseCalibration(
  qRaw: number[],
  zeroYaw = true,
  mode: 'static-live' | 'pose-tare' = 'pose-tare',
  samples = 0,
  gyroBias?: Vec3,
): AttitudeCalibration {
  const q0 = unit(qRaw);
  const uSensor = inverseRotate(q0, [0, 0, 1]) as Vec3;
  const mountQ = qFromTwoVectors([0, 0, 1], uSensor);
  const qLeveled = unit(qmul(q0, mountQ));
  const yaw0 = euler(qLeveled)[2];
  const yawOffsetRaw = zeroYaw ? unit(qEuler(0, 0, -yaw0)) : [1, 0, 0, 0];
  const yawOffsetQ: [number, number, number, number] = [
    yawOffsetRaw[0],
    yawOffsetRaw[1],
    yawOffsetRaw[2],
    yawOffsetRaw[3],
  ];
  const rawAngles = euler(q0);
  return {
    mountQ,
    yawOffsetQ,
    zeroYaw,
    mountRollDeg: rawAngles[0] / DEG,
    mountPitchDeg: rawAngles[1] / DEG,
    yawOffsetDeg: zeroYaw ? yaw0 / DEG : 0,
    gyroBias,
    samples,
    mode,
  };
}

/** Applies an attitude calibration to a body->NWU quaternion. */
export function applyAttitudeCalibration(
  qRaw: number[],
  cal: AttitudeCalibration | null,
): [number, number, number, number] {
  const q0 = unit(qRaw);
  if (!cal) return [q0[0], q0[1], q0[2], q0[3]];
  const aligned = unit(qmul(cal.yawOffsetQ, qmul(q0, cal.mountQ)));
  return [aligned[0], aligned[1], aligned[2], aligned[3]];
}

/** Returns a pose with calibrated quaternion and recomputed Euler/heading readouts. */
export function applyCalibrationToPose<T extends DescentPose>(
  pose: T,
  cal: AttitudeCalibration | null,
): T {
  if (!cal) return pose;
  const q = applyAttitudeCalibration(pose.q, cal);
  const angles = euler(q);
  const rollDeg = angles[0] / DEG;
  const pitchDeg = angles[1] / DEG;
  const yawDeg = angles[2] / DEG;
  const headingCwDeg = ((-yawDeg) % 360 + 360) % 360;
  return {
    ...pose,
    q,
    rollDeg,
    pitchDeg,
    yawDeg,
    headingCwDeg,
  };
}

function meanAndStd(vectors: Vec3[]): { mean: Vec3; maxStd: number } {
  const n = vectors.length;
  const mean: Vec3 = [0, 0, 0];
  for (const v of vectors) {
    mean[0] += v[0];
    mean[1] += v[1];
    mean[2] += v[2];
  }
  mean[0] /= n;
  mean[1] /= n;
  mean[2] /= n;
  const variance: Vec3 = [0, 0, 0];
  for (const v of vectors) {
    variance[0] += (v[0] - mean[0]) ** 2;
    variance[1] += (v[1] - mean[1]) ** 2;
    variance[2] += (v[2] - mean[2]) ** 2;
  }
  const denom = Math.max(1, n - 1);
  const maxStd = Math.max(
    Math.sqrt(variance[0] / denom),
    Math.sqrt(variance[1] / denom),
    Math.sqrt(variance[2] / denom),
  );
  return { mean, maxStd };
}

/**
 * Estimates static gyro bias and level/heading alignment from a short burst of stationary
 * live `sensors` snapshots. Rejects moving or invalid captures rather than producing bad bias.
 */
export function calibrateStaticSnapshots(
  snapshots: SensorSnapshot[],
  options: StaticCalibrationOptions,
): AttitudeCalibration {
  validateMap(options.imuMap, true);
  let magMapValid = false;
  if (options.useMagnetometer) {
    try {
      validateMap(options.magMap, false);
      magMapValid = true;
    } catch {
      magMapValid = false;
    }
  }

  const accSamples: Vec3[] = [];
  const gyroSamples: Vec3[] = [];
  const magSamples: Vec3[] = [];

  for (const snap of snapshots) {
    if (snap.initImu !== 0 || snap.readAcc !== 0 || snap.readGyro !== 0) continue;
    const acc = mapVector(snap.accG, options.imuMap);
    const gyro = mapVector(snap.gyroDps, options.imuMap);
    if (!acc.every(Number.isFinite) || !gyro.every(Number.isFinite)) continue;
    accSamples.push(acc);
    gyroSamples.push(gyro);
    if (magMapValid && snap.initMag === 0 && snap.readMag === 0) {
      const mag = mapVector(correctMag(snap.magUt, options.calibration), options.magMap);
      if (mag.every(Number.isFinite) && norm(mag) > 1) magSamples.push(mag);
    }
  }

  if (accSamples.length < 10) {
    throw new Error(`有效 IMU 静止采样不足（仅 ${accSamples.length} 帧，需要至少 10 帧）`);
  }

  const accStats = meanAndStd(accSamples);
  const gyroStats = meanAndStd(gyroSamples);
  const accNorm = norm(accStats.mean);
  if (!Number.isFinite(accNorm) || Math.abs(accNorm - 1) > 0.25) {
    throw new Error(`静止重力模长异常（${accNorm.toFixed(3)} g，应接近 1.00 g），请确认设备静止放平`);
  }
  if (accStats.maxStd > 0.06 || gyroStats.maxStd > 3.5) {
    throw new Error(
      `校准期间检测到设备晃动（加速度波动 ${accStats.maxStd.toFixed(3)} g，角速度波动 ${gyroStats.maxStd.toFixed(2)} deg/s），请保持静止后重试`,
    );
  }

  let qRaw: number[];
  if (magMapValid && magSamples.length >= 5) {
    const magMean = meanAndStd(magSamples).mean;
    qRaw =
      norm(magMean) > 1
        ? unit(qEuler(...compass(accStats.mean, magMean)))
        : unit(
            qEuler(
              Math.atan2(accStats.mean[1], accStats.mean[2]),
              Math.atan2(-accStats.mean[0], Math.hypot(accStats.mean[1], accStats.mean[2])),
              0,
            ),
          );
  } else {
    const roll = Math.atan2(accStats.mean[1], accStats.mean[2]);
    const pitch = Math.atan2(-accStats.mean[0], Math.hypot(accStats.mean[1], accStats.mean[2]));
    qRaw = unit(qEuler(roll, pitch, 0));
  }

  const gyroBias: Vec3 = [
    Math.round(gyroStats.mean[0] * 1e4) / 1e4,
    Math.round(gyroStats.mean[1] * 1e4) / 1e4,
    Math.round(gyroStats.mean[2] * 1e4) / 1e4,
  ];
  return computePoseCalibration(qRaw, options.zeroYaw, 'static-live', accSamples.length, gyroBias);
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
