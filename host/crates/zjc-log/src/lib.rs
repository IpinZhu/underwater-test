use serde::Serialize;
use std::collections::{BTreeMap, BTreeSet};
use std::io::Write;

pub const MAX_LOG_BYTES: usize = 33_550_336;
const PAGE_SIZE: usize = 256;
const MAX_POINTS: usize = 2000;
const WARNING_LIMIT: usize = 32;
const MIN_UTC_MS: u64 = 1_577_836_800_000;
const MAX_UTC_MS: u64 = 4_102_444_800_000;

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Point {
    pub time: f64,
    pub value: f64,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Series {
    pub key: String,
    pub label: String,
    pub unit: String,
    pub points: Vec<Point>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LogRow {
    pub session: u32,
    pub kind: String,
    pub time_us: u32,
    pub utc_ms: Option<u64>,
    pub flags: u8,
    pub raw_x: Option<i16>,
    pub raw_y: Option<i16>,
    pub raw_z: Option<i16>,
    pub x: Option<f64>,
    pub y: Option<f64>,
    pub z: Option<f64>,
    pub units: Option<String>,
    pub d1: Option<u32>,
    pub d2: Option<u32>,
    pub pressure_pa: Option<f64>,
    pub temperature_c: Option<f64>,
    pub depth_m: Option<f64>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DepthPoint {
    pub time: f64,
    pub depth_m: f64,
    pub pressure_pa: f64,
    pub temperature_c: f64,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DepthSeries {
    pub session: u32,
    pub density: f64,
    pub surface_pa: Option<i32>,
    pub points: Vec<DepthPoint>,
    pub invalid_time: usize,
    pub invalid_pressure: usize,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct LogView {
    pub selected_session: Option<u32>,
    pub utc_start_ms: Option<u64>,
    pub sessions: Vec<u32>,
    pub record_count: usize,
    pub valid_pages: usize,
    pub rejected_pages: usize,
    pub warnings: Vec<String>,
    pub series: Vec<Series>,
    pub preview: Vec<LogRow>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct IndexedSession {
    pub id: u32,
    pub start: u32,
    pub end: u32,
    pub records: u32,
    pub complete: bool,
    pub utc_ms: Option<u64>,
}

#[derive(Default)]
struct Warnings {
    items: BTreeSet<String>,
    overflow: bool,
}

impl Warnings {
    fn add(&mut self, message: impl Into<String>) {
        let message = message.into();
        if self.items.contains(&message) {
            return;
        }
        if self.items.len() < WARNING_LIMIT {
            self.items.insert(message);
        } else {
            self.overflow = true;
        }
    }

    fn finish(self) -> Vec<String> {
        let mut items: Vec<_> = self.items.into_iter().collect();
        if self.overflow {
            items.push("还有其他日志问题；提示已限量，原始文件与有效记录没有因此删减。".into());
        }
        items
    }
}

#[derive(Clone, PartialEq, Eq)]
struct Metadata {
    acceleration_range: u16,
    gyro_range: u16,
    surface_pa: i32,
    coefficients: [u16; 8],
    utc_start_ms: Option<u64>,
}

struct Scan {
    metadata: BTreeMap<u32, Option<Metadata>>,
    counts: BTreeMap<u32, BTreeMap<u8, usize>>,
    sessions: Vec<u32>,
    valid_pages: usize,
    rejected_pages: usize,
    warnings: Warnings,
}

fn u16_at(data: &[u8], offset: usize) -> u16 {
    u16::from_le_bytes([data[offset], data[offset + 1]])
}

fn u32_at(data: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes(data[offset..offset + 4].try_into().unwrap())
}

fn u64_at(data: &[u8], offset: usize) -> u64 {
    u64::from_le_bytes(data[offset..offset + 8].try_into().unwrap())
}

fn utc_iso(utc_ms: u64) -> String {
    let day = (utc_ms / 86_400_000) as i64;
    let millis = utc_ms % 86_400_000;
    let z = day + 719_468;
    let era = z / 146_097;
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1_460 + doe / 36_524 - doe / 146_096) / 365;
    let mut year = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let date = doy - (153 * mp + 2) / 5 + 1;
    let month = mp + if mp < 10 { 3 } else { -9 };
    year += i64::from(month <= 2);
    let seconds = millis / 1000;
    format!(
        "{year:04}-{month:02}-{date:02}T{:02}:{:02}:{:02}.{:03}Z",
        seconds / 3600,
        seconds % 3600 / 60,
        seconds % 60,
        millis % 1000
    )
}

fn crc32(bytes: &[u8]) -> u32 {
    let mut crc = !0u32;
    for byte in bytes {
        crc ^= u32::from(*byte);
        for _ in 0..8 {
            crc = (crc >> 1) ^ (0xedb8_8320 & 0u32.wrapping_sub(crc & 1));
        }
    }
    !crc
}

fn valid(page: &[u8]) -> bool {
    page.len() == PAGE_SIZE
        && &page[..4] == b"UWPG"
        && page[4] == 1
        && page[5] <= 2
        && u16_at(page, 6) <= 19
        && u16_at(page, 16) <= 228
        && (page[5] != 1 || u16_at(page, 16) == u16_at(page, 6) * 12)
        && u32_at(page, 252) == 0xc0de_c0de
        && crc32(&page[..248]) == u32_at(page, 248)
}

fn scan(data: &[u8], density: f64) -> Result<Scan, String> {
    if !density.is_finite() || !(1.0..=2000.0).contains(&density) {
        return Err("水密度必须是 1–2000 kg/m³ 的有限值".into());
    }
    if data.len() > MAX_LOG_BYTES {
        return Err(format!("日志超过设备可用记录区上限 {MAX_LOG_BYTES} 字节"));
    }
    let mut result = Scan {
        metadata: BTreeMap::new(),
        counts: BTreeMap::new(),
        sessions: Vec::new(),
        valid_pages: 0,
        rejected_pages: 0,
        warnings: Warnings::default(),
    };
    for (index, page) in data.chunks(PAGE_SIZE).enumerate() {
        if !valid(page) {
            if page.len() < PAGE_SIZE {
                result.rejected_pages += 1;
                result.warnings.add(format!(
                    "偏移 0x{:x} 的尾页被截断（{} 字节）；保留原始文件以便核查。",
                    index * PAGE_SIZE,
                    page.len()
                ));
            } else if page.iter().any(|byte| *byte != 0xff) {
                result.rejected_pages += 1;
                result.warnings.add(format!(
                    "偏移 0x{:x} 的页因格式、长度或 CRC 错误被拒绝。",
                    index * PAGE_SIZE
                ));
            }
            continue;
        }
        result.valid_pages += 1;
        let session = u32_at(page, 12);
        if page[5] == 0 {
            let size = usize::from(u16_at(page, 16));
            let signature = &page[20..28];
            let metadata = if size >= 44
                && (signature == b"UWCFG001" || (signature == b"UWCFG002" && size >= 61))
            {
                let utc_start_ms = if signature == b"UWCFG002" {
                    let epoch = u64_at(page, 72);
                    if page[80] == 1 && (MIN_UTC_MS..MAX_UTC_MS).contains(&epoch) {
                        Some(epoch)
                    } else {
                        if page[80] != 0 || epoch != 0 {
                            result.warnings.add(format!(
                                "会话 {session} 的 UTC 标志或时间范围无效；不生成绝对时间。"
                            ));
                        }
                        None
                    }
                } else {
                    None
                };
                Some(Metadata {
                    acceleration_range: u16_at(page, 36),
                    gyro_range: u16_at(page, 38),
                    surface_pa: u32_at(page, 40) as i32,
                    coefficients: std::array::from_fn(|i| u16_at(page, 48 + 2 * i)),
                    utc_start_ms,
                })
            } else {
                result.warnings.add(format!(
                    "会话 {session} 的元数据版本或长度不受支持；不猜测量程或压力校准。"
                ));
                None
            };
            if let Some(previous) = result.metadata.get(&session) {
                if previous != &metadata {
                    result.metadata.insert(session, None);
                    result.warnings.add(format!(
                        "会话 {session} 出现冲突的元数据，可能混合了重号会话；只保留原始向量和压力值。"
                    ));
                } else {
                    result.warnings.add(format!(
                        "会话 {session} 有重复元数据；请确认文件没有重复拼接，记录未自动去重。"
                    ));
                }
            } else {
                result.metadata.insert(session, metadata);
            }
        } else if page[5] == 1 && u16_at(page, 6) > 0 {
            if !result.counts.contains_key(&session) {
                result.sessions.push(session);
            }
            let counts = result.counts.entry(session).or_default();
            for record in page[20..20 + usize::from(u16_at(page, 16))].chunks_exact(12) {
                *counts.entry(record[0]).or_default() += 1;
            }
        }
    }
    if result.sessions.len() > 1 {
        result.warnings.add("日志包含多个会话；曲线、预览和 CSV 仅对应所选会话，不能将会话相对时间当作连续绝对时间。");
    }
    Ok(result)
}

fn selected_session(scan: &Scan, requested: Option<u32>) -> Result<Option<u32>, String> {
    if let Some(session) = requested {
        if !scan.counts.contains_key(&session) {
            return Err(format!("日志中不存在含有效记录的会话 {session}"));
        }
        Ok(Some(session))
    } else {
        Ok(scan.sessions.first().copied())
    }
}

fn pressure(coefficients: &[u16; 8], d1: u32, d2: u32) -> (f64, f64) {
    let c = coefficients.map(i64::from);
    let dt = i64::from(d2) - c[5] * 256;
    let temp = 2000 + dt * c[6] / 8_388_608;
    let sens = c[1] * 32_768 + c[3] * dt / 256;
    let off = c[2] * 65_536 + c[4] * dt / 128;
    let delta = temp - 2000;
    let (ti, mut oi, mut si) = if temp < 2000 {
        (
            3 * dt * dt / 8_589_934_592,
            3 * delta * delta / 2,
            5 * delta * delta / 8,
        )
    } else {
        (2 * dt * dt / 137_438_953_472, delta * delta / 16, 0)
    };
    if temp < -1500 {
        oi += 7 * (temp + 1500).pow(2);
        si += 4 * (temp + 1500).pow(2);
    }
    (
        ((i64::from(d1) * (sens - si) / 2_097_152 - (off - oi)) / 8192 * 10) as f64,
        (temp - ti) as f64 / 100.0,
    )
}

const ACCEL_RANGES: [u16; 8] = [2, 3, 4, 6, 8, 12, 16, 24];
const GYRO_RANGES: [u16; 5] = [125, 250, 500, 1000, 2000];

fn row(record: &[u8], session: u32, metadata: Option<&Option<Metadata>>, density: f64) -> LogRow {
    let kind = match record[0] {
        1 => "acceleration".into(),
        2 => "gyro".into(),
        3 => "magnetic".into(),
        4 => "pressure".into(),
        5 => "voltage".into(),
        6 => "diagnostics".into(),
        kind => format!("unknown_{kind}"),
    };
    let mut row = LogRow {
        session,
        kind,
        time_us: u32_at(record, 2),
        utc_ms: metadata
            .and_then(|meta| meta.as_ref())
            .and_then(|meta| meta.utc_start_ms)
            .filter(|_| u32_at(record, 2) <= 600_000_000)
            .map(|start| start + u64::from(u32_at(record, 2) / 1000)),
        flags: record[1],
        raw_x: None,
        raw_y: None,
        raw_z: None,
        x: None,
        y: None,
        z: None,
        units: None,
        d1: None,
        d2: None,
        pressure_pa: None,
        temperature_c: None,
        depth_m: None,
    };
    if record[0] == 4 {
        let d1 = u32::from_le_bytes([record[6], record[7], record[8], 0]);
        let d2 = u32::from_le_bytes([record[9], record[10], record[11], 0]);
        row.d1 = Some(d1);
        row.d2 = Some(d2);
        if let Some(Some(meta)) = metadata {
            if d1 != 0
                && d2 != 0
                && meta.coefficients[1..7]
                    .iter()
                    .all(|c| *c != 0 && *c != 0xffff)
            {
                let (pa, temp) = pressure(&meta.coefficients, d1, d2);
                row.pressure_pa = Some(pa);
                row.temperature_c = Some(temp);
                row.depth_m = Some((pa - f64::from(meta.surface_pa)) / (density * 9.80665));
            }
        }
    } else {
        let raw = std::array::from_fn::<_, 3, _>(|i| {
            i16::from_le_bytes([record[6 + 2 * i], record[7 + 2 * i]])
        });
        row.raw_x = Some(raw[0]);
        row.raw_y = Some(raw[1]);
        row.raw_z = Some(raw[2]);
        let scale = match record[0] {
            1 => match metadata {
                Some(Some(meta)) if ACCEL_RANGES.contains(&meta.acceleration_range) => {
                    Some((f64::from(meta.acceleration_range) / 32768.0, "g"))
                }
                _ => None,
            },
            2 => match metadata {
                Some(Some(meta)) if GYRO_RANGES.contains(&meta.gyro_range) => {
                    Some((f64::from(meta.gyro_range) / 32768.0, "deg/s"))
                }
                _ => None,
            },
            3 => Some((0.15, "uT")),
            5 => Some((1.0, "mV")),
            6 => Some((1.0, "count")),
            _ => Some((1.0, "raw")),
        };
        if let Some((scale, unit)) = scale {
            row.x = Some(f64::from(raw[0]) * scale);
            row.y = Some(f64::from(raw[1]) * scale);
            row.z = Some(f64::from(raw[2]) * scale);
            row.units = Some(unit.into());
        }
    }
    row
}

fn visit_rows(
    data: &[u8],
    selected: Option<u32>,
    metadata: &BTreeMap<u32, Option<Metadata>>,
    density: f64,
    mut visit: impl FnMut(u8, LogRow) -> Result<(), String>,
) -> Result<(), String> {
    let Some(selected) = selected else {
        return Ok(());
    };
    for page in data.chunks(PAGE_SIZE) {
        if valid(page) && page[5] == 1 && u32_at(page, 12) == selected {
            for record in page[20..20 + usize::from(u16_at(page, 16))].chunks_exact(12) {
                visit(
                    record[0],
                    row(record, selected, metadata.get(&selected), density),
                )?;
            }
        }
    }
    Ok(())
}

struct Sampler {
    width: usize,
    in_bucket: usize,
    min: Option<Point>,
    max: Option<Point>,
    first: Option<Point>,
    last: Option<Point>,
    points: Vec<Point>,
}

impl Sampler {
    fn new(count: usize) -> Self {
        Self {
            width: count.div_ceil((MAX_POINTS - 2) / 2).max(1),
            in_bucket: 0,
            min: None,
            max: None,
            first: None,
            last: None,
            points: Vec::with_capacity(MAX_POINTS),
        }
    }

    fn add(&mut self, point: Point) {
        if self.first.is_none() {
            self.first = Some(point.clone());
        }
        if self.min.as_ref().is_none_or(|p| point.value < p.value) {
            self.min = Some(point.clone());
        }
        if self.max.as_ref().is_none_or(|p| point.value > p.value) {
            self.max = Some(point.clone());
        }
        self.last = Some(point);
        self.in_bucket += 1;
        if self.in_bucket == self.width {
            self.flush();
        }
    }

    fn flush(&mut self) {
        if let Some(min) = self.min.take() {
            self.points.push(min);
        }
        if let Some(max) = self.max.take() {
            self.points.push(max);
        }
        self.in_bucket = 0;
    }

    fn finish(mut self) -> Vec<Point> {
        self.flush();
        if let Some(first) = self.first {
            self.points.push(first);
        }
        if let Some(last) = self.last {
            self.points.push(last);
        }
        self.points.sort_by(|a, b| a.time.total_cmp(&b.time));
        self.points
            .dedup_by(|a, b| a.time == b.time && a.value == b.value);
        self.points
    }
}

/// Complete, physical-unit IMU samples for offline analysis (never the plotted buckets).
/// Internal IPC packet: UWAI, u32 version, u32 JSON length, u32 count, UTF-8 JSON,
/// then 20-byte LE records: kind:u8, flags:u8, reserved:u16, time_us:u32, xyz:f32.
/// This does not change the on-device log or the existing CSV format.
pub fn analysis_packet(data: &[u8], session: u32) -> Result<Vec<u8>, String> {
    let scan = scan(data, 997.0)?;
    let selected = selected_session(&scan, Some(session))?;
    let meta = scan.metadata.get(&session).and_then(|m| m.as_ref());
    let mut records = Vec::new();
    let mut counts = [0usize; 3];
    let mut invalid_time = 0usize;
    let mut unknown_units = 0usize;
    visit_rows(data, selected, &scan.metadata, 997.0, |kind, row| {
        if !(1..=3).contains(&kind) {
            return Ok(());
        }
        if row.time_us > 600_000_000 {
            invalid_time += 1;
            return Ok(());
        }
        let (Some(x), Some(y), Some(z)) = (row.x, row.y, row.z) else {
            unknown_units += 1;
            return Ok(());
        };
        if ![x, y, z].iter().all(|v| v.is_finite()) {
            unknown_units += 1;
            return Ok(());
        }
        records.extend_from_slice(&[kind, row.flags, 0, 0]);
        records.extend_from_slice(&row.time_us.to_le_bytes());
        for v in [x, y, z] {
            records.extend_from_slice(&(v as f32).to_le_bytes());
        }
        counts[usize::from(kind - 1)] += 1;
        Ok(())
    })?;
    let header = serde_json::json!({
        "schema":"zjc-analysis-input-v1", "session":session,
        "utcStartMs":meta.and_then(|m| m.utc_start_ms),
        "sourceCrc32":format!("{:08x}",crc32(data)), "simulated":false,
        "counts":counts,"invalidTime":invalid_time,"unknownUnits":unknown_units,
        "accelerationRange":meta.map(|m| m.acceleration_range),
        "gyroRange":meta.map(|m| m.gyro_range),
        "warnings":scan.warnings.finish(),
    });
    let json = serde_json::to_vec(&header).map_err(|e| e.to_string())?;
    let mut packet = Vec::with_capacity(16 + json.len() + records.len());
    packet.extend_from_slice(b"UWAI");
    packet.extend_from_slice(&1u32.to_le_bytes());
    packet.extend_from_slice(&(json.len() as u32).to_le_bytes());
    packet.extend_from_slice(&(counts.iter().sum::<usize>() as u32).to_le_bytes());
    packet.extend_from_slice(&json);
    packet.extend_from_slice(&records);
    Ok(packet)
}

/// Complete depth timeline for a single session (without plot decimation) for 3D descent replay.
pub fn depth_series(data: &[u8], density: f64, session: u32) -> Result<DepthSeries, String> {
    let scan = scan(data, density)?;
    let selected = selected_session(&scan, Some(session))?;
    let meta = scan.metadata.get(&session).and_then(|m| m.as_ref());
    let mut points = Vec::new();
    let mut invalid_time = 0usize;
    let mut invalid_pressure = 0usize;
    visit_rows(data, selected, &scan.metadata, density, |kind, row| {
        if kind != 4 {
            return Ok(());
        }
        if row.time_us > 600_000_000 {
            invalid_time += 1;
            return Ok(());
        }
        let (Some(depth_m), Some(pressure_pa), Some(temperature_c)) =
            (row.depth_m, row.pressure_pa, row.temperature_c)
        else {
            invalid_pressure += 1;
            return Ok(());
        };
        if ![depth_m, pressure_pa, temperature_c]
            .iter()
            .all(|v| v.is_finite())
        {
            invalid_pressure += 1;
            return Ok(());
        }
        points.push(DepthPoint {
            time: f64::from(row.time_us) / 1_000_000.0,
            depth_m,
            pressure_pa,
            temperature_c,
        });
        Ok(())
    })?;
    points.sort_by(|a, b| a.time.total_cmp(&b.time));
    points.dedup_by(|a, b| a.time == b.time);
    Ok(DepthSeries {
        session,
        density,
        surface_pa: meta.map(|m| m.surface_pa),
        points,
        invalid_time,
        invalid_pressure,
    })
}

pub fn decode(data: &[u8], density: f64, session: Option<u32>) -> Result<LogView, String> {
    let mut scan = scan(data, density)?;
    let selected = selected_session(&scan, session)?;
    let counts = selected.and_then(|s| scan.counts.get(&s));
    let record_count = counts.map_or(0, |c| c.values().sum());
    let mut preview = Vec::new();
    let mut sampled: BTreeMap<String, (String, String, Sampler)> = BTreeMap::new();
    let metadata = selected.and_then(|s| scan.metadata.get(&s));
    let utc_start_ms = metadata
        .and_then(|meta| meta.as_ref())
        .and_then(|meta| meta.utc_start_ms);
    if utc_start_ms.is_none() && record_count > 0 {
        scan.warnings
            .add("所选会话未校准 UTC 或元数据无效；不生成绝对时间，请使用相对 time_us。");
    } else if utc_start_ms.is_some() {
        scan.warnings.add(
            "UTC 由上位机校准的会话起点推算；内部时钟会漂移，毫秒显示精度不等于校时或采样精度。",
        );
    }
    if metadata.is_none() && record_count > 0 {
        scan.warnings
            .add("缺少所选会话的元数据；IMU 仅保留原始计数，压力仅保留 D1/D2。");
    }
    if let Some(Some(meta)) = metadata {
        if !ACCEL_RANGES.contains(&meta.acceleration_range)
            || !GYRO_RANGES.contains(&meta.gyro_range)
        {
            scan.warnings
                .add("元数据包含不受支持的 IMU 量程；对应通道只保留原始值，不猜测单位换算。");
        }
    }
    let mut estimated = false;
    let mut overflow = false;
    let mut abnormal_time = false;
    let mut invalid_pressure = false;
    let mut unknown = false;
    let mut diagnostic_loss = false;
    visit_rows(data, selected, &scan.metadata, density, |kind, row| {
        estimated |= row.flags & 1 != 0;
        overflow |= row.flags & 2 != 0;
        abnormal_time |= row.time_us > 600_000_000;
        invalid_pressure |= kind == 4 && row.pressure_pa.is_none();
        unknown |= !(1..=6).contains(&kind);
        diagnostic_loss |= kind == 6
            && [row.raw_x, row.raw_y, row.raw_z]
                .iter()
                .flatten()
                .any(|v| *v != 0);
        let total = counts.and_then(|c| c.get(&kind)).copied().unwrap_or(1);
        let mut add = |suffix: &str, label: &str, unit: &str, value: Option<f64>| {
            if let Some(value) = value {
                let entry = sampled
                    .entry(format!("{}.{suffix}", row.kind))
                    .or_insert_with(|| (label.into(), unit.into(), Sampler::new(total)));
                entry.2.add(Point {
                    time: f64::from(row.time_us) / 1_000_000.0,
                    value,
                });
            }
        };
        match kind {
            1..=3 => {
                let title = match kind {
                    1 => "加速度",
                    2 => "角速度",
                    _ => "地磁",
                };
                let unit = row.units.as_deref().unwrap_or("raw");
                add("x", &format!("{title} X"), unit, row.x);
                add("y", &format!("{title} Y"), unit, row.y);
                add("z", &format!("{title} Z"), unit, row.z);
            }
            4 => {
                add("pressure_pa", "压力", "Pa", row.pressure_pa);
                add("temperature_c", "温度", "°C", row.temperature_c);
                add("depth_m", "深度", "m", row.depth_m);
            }
            5 => add("x", "系统电压", "mV", row.x),
            6 => {
                add("x", "FIFO 丢失事件累计", "count", row.x);
                add("y", "I/O 错误累计", "count", row.y);
                add("z", "记录队列丢弃累计", "count", row.z);
            }
            _ => {}
        }
        if preview.len() < 200 {
            preview.push(row);
        }
        Ok(())
    })?;
    if estimated {
        scan.warnings.add("部分采样时间是估计值（flags bit0）；微秒分辨率不代表微秒精度。time_us 始终是会话相对时间，UTC 列由校时锚点推算。");
    }
    if overflow || diagnostic_loss {
        scan.warnings
            .add("记录标志或诊断计数报告 FIFO 丢失、I/O 错误或队列丢弃；请核查数据完整性。");
    }
    if abnormal_time {
        scan.warnings.add("存在超出 600 秒的相对时间，可能是已知 start 边界 uint32 下溢；异常原始时间保留在完整 CSV 中，未静默过滤；曲线与预览仍受显示数量上限约束。");
    }
    if invalid_pressure {
        scan.warnings.add("部分压力记录没有可用的 30BA 校准或原始 D1/D2 无效；保留 D1/D2，但不生成压力、温度或深度。");
    }
    if unknown {
        scan.warnings
            .add("存在未知记录类型；原始值保留在预览和 CSV 中，不生成猜测性的曲线。");
    }
    if record_count == 0 {
        scan.warnings.add("日志中没有有效的采样记录。");
    }
    Ok(LogView {
        selected_session: selected,
        utc_start_ms,
        sessions: scan.sessions,
        record_count,
        valid_pages: scan.valid_pages,
        rejected_pages: scan.rejected_pages,
        warnings: scan.warnings.finish(),
        series: sampled
            .into_iter()
            .map(|(key, (label, unit, sampler))| Series {
                key,
                label,
                unit,
                points: sampler.finish(),
            })
            .collect(),
        preview,
    })
}

pub fn write_csv<W: Write>(
    data: &[u8],
    density: f64,
    session: Option<u32>,
    mut writer: W,
) -> Result<(), String> {
    let scan = scan(data, density)?;
    let selected = selected_session(&scan, session)?;
    writer.write_all(b"\xef\xbb\xbfsession,type,time_us,flags,raw_x,raw_y,raw_z,x,y,z,units,d1,d2,pressure_pa,temperature_c,depth_m,utc_ms,utc_iso\r\n")
        .map_err(|e| e.to_string())?;
    fn field<T: ToString>(value: Option<T>) -> String {
        value.map_or_else(String::new, |v| v.to_string())
    }
    visit_rows(data, selected, &scan.metadata, density, |_, row| {
        writeln!(
            writer,
            "{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}\r",
            row.session,
            row.kind,
            row.time_us,
            row.flags,
            field(row.raw_x),
            field(row.raw_y),
            field(row.raw_z),
            field(row.x),
            field(row.y),
            field(row.z),
            field(row.units),
            field(row.d1),
            field(row.d2),
            field(row.pressure_pa),
            field(row.temperature_c),
            field(row.depth_m),
            field(row.utc_ms),
            field(row.utc_ms.map(utc_iso)),
        )
        .map_err(|e| e.to_string())
    })?;
    writer.flush().map_err(|e| e.to_string())
}

fn make_page(kind: u8, session: u32, sequence: u32, payload: &[u8], count: u16) -> [u8; PAGE_SIZE] {
    let mut page = [0xff; PAGE_SIZE];
    page[..4].copy_from_slice(b"UWPG");
    page[4] = 1;
    page[5] = kind;
    page[6..8].copy_from_slice(&count.to_le_bytes());
    page[8..12].copy_from_slice(&sequence.to_le_bytes());
    page[12..16].copy_from_slice(&session.to_le_bytes());
    page[16..18].copy_from_slice(&(payload.len() as u16).to_le_bytes());
    page[18..20].fill(0);
    page[20..20 + payload.len()].copy_from_slice(payload);
    let crc = crc32(&page[..248]);
    page[248..252].copy_from_slice(&crc.to_le_bytes());
    page[252..256].copy_from_slice(&0xc0de_c0deu32.to_le_bytes());
    page
}

pub fn demo_log() -> Vec<u8> {
    let mut log = Vec::new();
    let coefficients = [0u16, 32768, 16384, 16000, 12000, 30000, 28000, 0];
    let mut sequence = 0;
    for session in [1, 2] {
        let mut metadata = [0u8; 64];
        metadata[..8].copy_from_slice(if session == 1 {
            b"UWCFG001"
        } else {
            b"UWCFG002"
        });
        for (offset, value) in [
            (8, 1600u16),
            (10, 1000),
            (12, 100),
            (14, 50),
            (16, 24),
            (18, 2000),
        ] {
            metadata[offset..offset + 2].copy_from_slice(&value.to_le_bytes());
        }
        metadata[20..24].copy_from_slice(&101_325i32.to_le_bytes());
        for (i, coefficient) in coefficients.iter().enumerate() {
            metadata[28 + 2 * i..30 + 2 * i].copy_from_slice(&coefficient.to_le_bytes());
        }
        metadata[48..52].copy_from_slice(&2000u32.to_le_bytes());
        if session == 2 {
            metadata[52..60].copy_from_slice(&1_793_059_200_000u64.to_le_bytes());
            metadata[60] = 1;
        }
        log.extend(make_page(0, session, sequence, &metadata, 0));
        sequence += 1;
        let mut payload = Vec::new();
        for i in 0..600u32 {
            let t = f64::from(i) * 0.05;
            for kind in 1..=6u8 {
                let mut record = [0u8; 12];
                record[0] = kind;
                record[1] = if kind <= 3 {
                    5
                } else if kind == 4 {
                    1
                } else {
                    0
                };
                record[2..6].copy_from_slice(&(i * 50_000).to_le_bytes());
                if kind == 4 {
                    let d1 = (2_259_272.0 + 25_000.0 * (t / 8.0).sin().powi(2)) as u32;
                    record[6..9].copy_from_slice(&d1.to_le_bytes()[..3]);
                    record[9..12].copy_from_slice(&7_680_000u32.to_le_bytes()[..3]);
                } else {
                    let xyz = match kind {
                        1 => [
                            (t * 2.0).sin() * 1400.0,
                            (t * 1.6).cos() * 800.0,
                            1365.0 + t.sin() * 120.0,
                        ],
                        2 => [
                            t.sin() * 300.0,
                            (t * 0.8).sin() * 160.0,
                            (t * 0.6).cos() * 100.0,
                        ],
                        3 => [
                            170.0 + t.sin() * 8.0,
                            80.0 + t.cos() * 5.0,
                            250.0 + t.sin() * 3.0,
                        ],
                        5 => [4050.0 - t * 2.0, 0.0, 0.0],
                        _ => [0.0; 3],
                    };
                    for (axis, value) in xyz.into_iter().enumerate() {
                        record[6 + axis * 2..8 + axis * 2]
                            .copy_from_slice(&(value as i16).to_le_bytes());
                    }
                }
                payload.extend(record);
                if payload.len() == 19 * 12 {
                    log.extend(make_page(1, session, sequence, &payload, 19));
                    sequence += 1;
                    payload.clear();
                }
            }
        }
        if !payload.is_empty() {
            log.extend(make_page(
                1,
                session,
                sequence,
                &payload,
                (payload.len() / 12) as u16,
            ));
            sequence += 1;
        }
        let mut end = [0u8; 8];
        end[..4].copy_from_slice(&3600u32.to_le_bytes());
        log.extend(make_page(2, session, sequence, &end, 0));
        sequence += 1;
    }
    log
}

pub fn index_sessions(data: &[u8]) -> Vec<IndexedSession> {
    let mut sessions: Vec<IndexedSession> = Vec::new();
    for (index, page) in data.chunks(PAGE_SIZE).enumerate() {
        if !valid(page) {
            continue;
        }
        let id = u32_at(page, 12);
        if id == 0 {
            continue;
        }
        let start = (index * PAGE_SIZE) as u32;
        let end = start + PAGE_SIZE as u32;
        let kind = page[5];
        let count = u32::from(u16_at(page, 6));
        let entry = match sessions.last_mut() {
            Some(last) if last.id == id => {
                last.end = end;
                last
            }
            _ => {
                sessions.push(IndexedSession {
                    id,
                    start,
                    end,
                    records: 0,
                    complete: false,
                    utc_ms: None,
                });
                sessions.last_mut().unwrap()
            }
        };
        if kind == 0 && entry.utc_ms.is_none() {
            let size = usize::from(u16_at(page, 16));
            if size >= 61 && &page[20..28] == b"UWCFG002" && page[80] == 1 {
                let epoch = u64_at(page, 72);
                if (MIN_UTC_MS..MAX_UTC_MS).contains(&epoch) {
                    entry.utc_ms = Some(epoch);
                }
            }
        } else if kind == 1 {
            entry.records = entry.records.saturating_add(count);
        } else if kind == 2 {
            entry.complete = true;
        }
    }
    sessions
}

#[cfg(test)]
mod tests;
