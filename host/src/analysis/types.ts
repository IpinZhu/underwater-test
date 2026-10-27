export type Vec3 = [number, number, number];
export type Matrix = number[][];
export type AxisMap = [number, number, number];
export interface Stream { t: Float64Array; v: Float64Array; flags: Uint8Array }
export interface InputMeta {
  schema: string; session: number; utcStartMs: number | null; sourceCrc32: string;
  simulated: boolean; counts: number[]; invalidTime: number; unknownUnits: number;
  accelerationRange: number | null; gyroRange: number | null; warnings: string[];
}
export interface AnalysisInput { meta: InputMeta; acceleration: Stream; gyro: Stream; magnetic: Stream; duplicates: number }
export interface Calibration {
  schema: 'zjc-mag-calibration-v1'; method: 'ellipsoid-irls' | 'manual';
  bias: Vec3; matrix: Matrix; radius: number; residual: number | null;
  coverage: number | null; samples: number; rejected: number; condition: number;
  source: string; session: number | null; from: number; to: number;
}
export interface AnalysisOptions {
  from: number; to: number; outputHz: number;
  algorithm: 'ekf' | 'complementary' | 'compass';
  filter: 'none' | 'mean' | 'median' | 'lowpass' | 'kalman';
  window: number; cutoffHz: number; filterQRatio: number; filterR: Vec3;
  accMap: AxisMap; gyroMap: AxisMap; magMap: AxisMap; axesConfirmed: boolean;
  gyroBias: Vec3; allowUncalibrated: boolean;
  accTolerance: number; magTolerance: number; magneticInnovationDeg: number;
  gyroNoiseDeg: number; accDirectionNoise: number; magDirectionNoise: number;
  complementaryTau: number; maxGap: number; accMaxAge: number; magMaxAge: number;
}
export const DEFAULT_OPTIONS: AnalysisOptions = {
  from: 0, to: 60, outputHz: 100, algorithm: 'ekf', filter: 'lowpass',
  window: 5, cutoffHz: 20, filterQRatio: 1, filterR: [0.0025, 0.25, 0.25],
  accMap: [1,2,3], gyroMap: [1,2,3], magMap: [1,2,3], axesConfirmed: false,
  gyroBias: [0,0,0], allowUncalibrated: false, accTolerance: 0.15,
  magTolerance: 0.25, magneticInnovationDeg: 45, gyroNoiseDeg: 0.5,
  accDirectionNoise: 0.05, magDirectionNoise: 0.08, complementaryTau: 0.5,
  maxGap: 0.1, accMaxAge: 0.05, magMaxAge: 0.2,
};
export const COLUMNS = ['time_s','roll_deg','pitch_deg','yaw_deg','delta_roll_deg','delta_pitch_deg','delta_yaw_deg','heading_cw_deg','compass_roll_deg','compass_pitch_deg','compass_yaw_deg','ax_g','ay_g','az_g','gx_dps','gy_dps','gz_dps','mx_cal_uT','my_cal_uT','mz_cal_uT','acc_norm_g','mag_norm_uT','acc_used','mag_used','segment','source_flags','qw','qx','qy','qz'] as const;
export interface AnalysisResult {
  schema: 'zjc-attitude-analysis-v1'; meta: InputMeta; options: AnalysisOptions;
  calibration: Calibration | null; columns: string[]; rows: Float64Array;
  warnings: string[]; counts: Record<string, number>; duration: number;
}
