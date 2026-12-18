use host_transport::Link;
use serde::{Deserialize, Serialize};
use std::{
    collections::VecDeque,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
use tokio::time::timeout;

pub const LOG_LIMIT: u32 = 32 * 1024 * 1024 - 4096;
pub const SERIAL_BAUD: u32 = 115_200;
const UTC_MIN_MS: u64 = 1_577_836_800_000;
const UTC_MAX_MS_EXCLUSIVE: u64 = 4_102_444_800_000;
const CHUNK: u32 = 8192;
const MAX_SESSIONS_RESPONSE: usize = 256;
type Result<T> = std::result::Result<T, String>;

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct Config {
    pub duration_s: u32,
    pub autostart: bool,
    pub surface_pa: i32,
}
impl Default for Config {
    fn default() -> Self {
        Self {
            duration_s: 600,
            autostart: false,
            surface_pa: 101325,
        }
    }
}
impl Config {
    pub fn validate(&self) -> Result<()> {
        if !(1..=600).contains(&self.duration_s) || !(30000..=200000).contains(&self.surface_pa) {
            return Err("记录时长须为 1–600 秒，水面压力须为 30000–200000 Pa".into());
        }
        Ok(())
    }
}
#[derive(Clone, Copy, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Parameters {
    #[serde(flatten)]
    pub config: Config,
    pub persisted: bool,
}
#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DeviceStatus {
    pub state: String,
    pub session: u32,
    pub end: u32,
    pub committed: u32,
    pub queued: u32,
    pub dropped: u32,
    pub fifo_loss: u32,
    pub io_errors: u32,
    pub supply_mv: u32,
    pub error: u32,
}
impl Default for DeviceStatus {
    fn default() -> Self {
        Self {
            state: "idle".into(),
            session: 0,
            end: 0,
            committed: 0,
            queued: 0,
            dropped: 0,
            fifo_loss: 0,
            io_errors: 0,
            supply_mv: 4100,
            error: 0,
        }
    }
}
#[derive(Clone, Copy, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct TimeStatus {
    pub valid: bool,
    pub utc_ms: Option<u64>,
}
impl Default for TimeStatus {
    fn default() -> Self {
        Self {
            valid: false,
            utc_ms: None,
        }
    }
}
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct DeviceSession {
    pub id: u32,
    pub start: u32,
    pub end: u32,
    pub records: u32,
    pub complete: bool,
    pub utc_ms: Option<u64>,
}
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SessionList {
    pub sessions: Vec<DeviceSession>,
    pub truncated: bool,
}
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct DownloadRange {
    pub start: u32,
    pub end: u32,
}
#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Connection {
    pub parameters: Parameters,
    pub status: DeviceStatus,
    pub time_status: TimeStatus,
    pub sessions: SessionList,
    pub simulated: bool,
}
#[derive(Serialize)]
pub struct ControlResult {
    pub message: String,
    pub status: DeviceStatus,
    pub parameters: Parameters,
}
#[derive(Clone, Debug, PartialEq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SensorSnapshot {
    pub init_imu: u8,
    pub init_mag: u8,
    pub init_pressure: u8,
    pub init_flash: u8,
    pub read_acc: u8,
    pub read_gyro: u8,
    pub read_mag: u8,
    pub acc_raw: [i16; 3],
    pub gyro_raw: [i16; 3],
    pub mag_raw: [i16; 3],
    pub acc_g: [f64; 3],
    pub gyro_dps: [f64; 3],
    pub mag_ut: [f64; 3],
    pub mag_fresh: bool,
    pub pressure_pa: i32,
    pub temperature_c: f64,
    pub surface_pa: i32,
    pub simulated: bool,
}
const LIVE_ACCEL_G_PER_LSB: f64 = 16.0 / 32768.0;
const LIVE_GYRO_DPS_PER_LSB: f64 = 2000.0 / 32768.0;
const LIVE_MAG_UT_PER_LSB: f64 = 0.15;
fn field<'a>(line: &'a str, key: &str) -> Result<&'a str> {
    let mut values = line
        .split_whitespace()
        .filter_map(|part| part.split_once('='))
        .filter(|(name, _)| *name == key)
        .map(|(_, value)| value);
    let value = values.next().ok_or_else(|| format!("设备应答缺少 {key}"))?;
    if values.next().is_some() {
        return Err(format!("设备应答重复字段 {key}"));
    }
    Ok(value)
}
fn number(line: &str, key: &str) -> Result<u32> {
    field(line, key)?
        .parse()
        .map_err(|_| format!("设备字段 {key} 无效"))
}
fn boolean(line: &str, key: &str) -> Result<bool> {
    match field(line, key)? {
        "0" => Ok(false),
        "1" => Ok(true),
        _ => Err(format!("设备字段 {key} 无效")),
    }
}
pub fn parse_parameters(line: &str) -> Result<Parameters> {
    if !line.starts_with("UWCONFIG 1 ") {
        return Err("不支持的设备配置协议".into());
    }
    let config = Config {
        duration_s: number(line, "duration_s")?,
        autostart: boolean(line, "autostart")?,
        surface_pa: field(line, "surface_pa")?
            .parse()
            .map_err(|_| "水面压力格式错误")?,
    };
    config.validate()?;
    Ok(Parameters {
        config,
        persisted: boolean(line, "persisted")?,
    })
}
pub fn parse_time_status(line: &str) -> Result<TimeStatus> {
    let parts: Vec<_> = line.split_whitespace().collect();
    if parts.len() != 4 || parts[0] != "UWTIME" || parts[1] != "1" {
        return Err("不支持的设备时间协议".into());
    }
    let valid = boolean(line, "valid")?;
    let utc_ms: u64 = field(line, "utc_ms")?
        .parse()
        .map_err(|_| "设备 UTC 毫秒格式无效")?;
    if valid {
        if !(UTC_MIN_MS..UTC_MAX_MS_EXCLUSIVE).contains(&utc_ms) {
            return Err("设备 UTC 时间超出支持范围".into());
        }
        Ok(TimeStatus {
            valid: true,
            utc_ms: Some(utc_ms),
        })
    } else if utc_ms == 0 {
        Ok(TimeStatus::default())
    } else {
        Err("设备时间未校准却返回非零 UTC".into())
    }
}
pub fn parse_status(line: &str) -> Result<DeviceStatus> {
    let state = field(line, "state")?;
    if !matches!(state, "idle" | "erasing" | "recording/draining") {
        return Err("未知设备状态".into());
    }
    let end = number(line, "end")?;
    if end > LOG_LIMIT || end % 256 != 0 {
        return Err("设备日志末地址越界或未对齐".into());
    }
    Ok(DeviceStatus {
        state: state.into(),
        end,
        session: number(line, "session")?,
        committed: number(line, "committed")?,
        queued: number(line, "queued")?,
        dropped: number(line, "dropped")?,
        fifo_loss: number(line, "fifo_loss")?,
        io_errors: number(line, "io_errors")?,
        supply_mv: number(line, "supply_mv")?,
        error: number(line, "error")?,
    })
}
pub fn parse_sessions_header(line: &str) -> Result<(usize, bool)> {
    let parts: Vec<_> = line.split_whitespace().collect();
    if parts.len() != 4 || parts[0] != "UWSESSIONS" || parts[1] != "1" {
        return Err("不支持的设备会话列表协议".into());
    }
    let count = number(line, "count")? as usize;
    if count > MAX_SESSIONS_RESPONSE {
        return Err("设备返回会话数量超出上限".into());
    }
    let truncated = boolean(line, "truncated")?;
    Ok((count, truncated))
}
pub fn parse_session_line(line: &str) -> Result<DeviceSession> {
    let parts: Vec<_> = line.split_whitespace().collect();
    if parts.len() != 8 || parts[0] != "UWSESSION" {
        return Err("设备会话项格式无效".into());
    }
    let id = number(line, "id")?;
    let start = number(line, "start")?;
    let end = number(line, "end")?;
    if id == 0 || start >= end || end > LOG_LIMIT || start % 256 != 0 || end % 256 != 0 {
        return Err("设备会话地址范围无效或未对齐".into());
    }
    let records = number(line, "records")?;
    let complete = boolean(line, "complete")?;
    let utc_valid = boolean(line, "utc_valid")?;
    let utc_raw: u64 = field(line, "utc_ms")?
        .parse()
        .map_err(|_| "设备会话 UTC 毫秒格式无效")?;
    let utc_ms = if utc_valid {
        if !(UTC_MIN_MS..UTC_MAX_MS_EXCLUSIVE).contains(&utc_raw) {
            return Err("设备会话 UTC 时间超出支持范围".into());
        }
        Some(utc_raw)
    } else if utc_raw == 0 {
        None
    } else {
        return Err("设备会话未校时却返回非零 UTC".into());
    };
    Ok(DeviceSession {
        id,
        start,
        end,
        records,
        complete,
        utc_ms,
    })
}
pub fn parse_clear_ack(line: &str) -> Result<u32> {
    let parts: Vec<_> = line.split_whitespace().collect();
    if parts.len() != 3 || parts[0] != "UWCLEAR" || parts[1] != "1" {
        return Err("不支持的设备清空协议".into());
    }
    let bytes = number(line, "bytes")?;
    if bytes > LOG_LIMIT || bytes % 4096 != 0 {
        return Err("设备返回清空字节数越界或未对齐".into());
    }
    Ok(bytes)
}
fn byte_field(line: &str, key: &str) -> Result<u8> {
    field(line, key)?
        .parse()
        .map_err(|_| format!("设备字段 {key} 无效"))
}
fn vec3_i16(line: &str, key: &str) -> Result<[i16; 3]> {
    let parts: Vec<_> = field(line, key)?.split(',').collect();
    if parts.len() != 3 {
        return Err(format!("传感器向量 {key} 长度无效"));
    }
    let mut out = [0i16; 3];
    for (slot, part) in out.iter_mut().zip(parts) {
        *slot = part
            .parse()
            .map_err(|_| format!("传感器向量 {key} 数值无效"))?;
    }
    Ok(out)
}
pub fn parse_sensors(line: &str, surface_pa: i32) -> Result<SensorSnapshot> {
    let (init_part, read_part) = line
        .strip_prefix("init ")
        .and_then(|rest| rest.split_once("; "))
        .ok_or("不支持的传感器即时读数格式")?;
    let read_parts: Vec<_> = field(read_part, "read")?.split('/').collect();
    if read_parts.len() != 3 {
        return Err("传感器读取状态格式无效".into());
    }
    let read_acc = read_parts[0].parse().map_err(|_| "加速度读取状态无效")?;
    let read_gyro = read_parts[1].parse().map_err(|_| "陀螺读取状态无效")?;
    let read_mag = read_parts[2].parse().map_err(|_| "地磁读取状态无效")?;
    let acc_raw = vec3_i16(read_part, "acc")?;
    let gyro_raw = vec3_i16(read_part, "gyro")?;
    let mag_raw = vec3_i16(read_part, "mag")?;
    let pressure_pa: i32 = field(read_part, "pressure_pa")?
        .parse()
        .map_err(|_| "即时压力格式无效")?;
    let temp_centi: i32 = field(read_part, "temp_centi")?
        .parse()
        .map_err(|_| "即时温度格式无效")?;
    Ok(SensorSnapshot {
        init_imu: byte_field(init_part, "imu")?,
        init_mag: byte_field(init_part, "mag")?,
        init_pressure: byte_field(init_part, "pressure")?,
        init_flash: byte_field(init_part, "flash")?,
        read_acc,
        read_gyro,
        read_mag,
        acc_raw,
        gyro_raw,
        mag_raw,
        acc_g: acc_raw.map(|v| f64::from(v) * LIVE_ACCEL_G_PER_LSB),
        gyro_dps: gyro_raw.map(|v| f64::from(v) * LIVE_GYRO_DPS_PER_LSB),
        mag_ut: mag_raw.map(|v| f64::from(v) * LIVE_MAG_UT_PER_LSB),
        mag_fresh: boolean(read_part, "fresh")?,
        pressure_pa,
        temperature_c: f64::from(temp_centi) / 100.0,
        surface_pa,
        simulated: false,
    })
}

pub struct Wire {
    link: Link,
    pending: VecDeque<u8>,
    faulted: bool,
    surface_pa: i32,
}
impl Wire {
    fn new(link: Link) -> Self {
        Self {
            link,
            pending: VecDeque::new(),
            faulted: false,
            surface_pa: Config::default().surface_pa,
        }
    }
    async fn line(&mut self) -> Result<String> {
        loop {
            if let Some(pos) = self.pending.iter().position(|b| *b == b'\n') {
                if pos > 1024 {
                    return Err("设备文本应答过长".into());
                }
                let bytes: Vec<_> = self.pending.drain(..=pos).collect();
                return String::from_utf8(bytes)
                    .map(|s| s.trim_end_matches(['\r', '\n']).to_owned())
                    .map_err(|_| "设备应答不是 ASCII/UTF-8 文本".into());
            }
            if self.pending.len() > 1024 {
                return Err("设备文本应答缺少换行".into());
            }
            let bytes = self.link.receive().await.map_err(|e| e.to_string())?;
            self.pending.extend(bytes);
        }
    }
    async fn exchange(&mut self, command: &str, prefix: &str, seconds: u64) -> Result<String> {
        let result = timeout(Duration::from_secs(seconds), async {
            self.link
                .send(format!("{command}\n").as_bytes())
                .await
                .map_err(|e| e.to_string())?;
            for _ in 0..64 {
                let line = self.line().await?;
                if line.starts_with("ERR ") {
                    return Ok((false, line));
                }
                if line.starts_with(prefix) {
                    return Ok((true, line));
                }
                if !(line.is_empty()
                    || line.starts_with("Underwater recorder ")
                    || line.starts_with("READY:")
                    || line.starts_with("STOPPED")
                    || line == "CLEARED"
                    || line == "ERASED"
                    || line.starts_with("HARDWARE TEST MODE:"))
                {
                    return Err(format!("非预期设备应答：{line}"));
                }
            }
            Err("设备应答数量超限".into())
        })
        .await;
        match result {
            Ok(Ok((true, line))) => Ok(line),
            Ok(Ok((false, line))) => Err(format!("设备拒绝命令：{line}")),
            result => {
                self.faulted = true;
                match result {
                    Ok(Err(e)) => Err(e),
                    _ => Err("设备通信超时；已断开，请重新连接".into()),
                }
            }
        }
    }
    async fn binary(&mut self, size: usize) -> Result<Vec<u8>> {
        let result = timeout(Duration::from_secs(6), async {
            let mut bytes = Vec::with_capacity(size);
            while bytes.len() < size {
                let n = (size - bytes.len()).min(self.pending.len());
                bytes.extend(self.pending.drain(..n));
                if bytes.len() == size {
                    break;
                }
                self.pending
                    .extend(self.link.receive().await.map_err(|e| e.to_string())?);
            }
            Ok::<_, String>(bytes)
        })
        .await;
        match result {
            Ok(Ok(bytes)) => Ok(bytes),
            other => {
                self.faulted = true;
                match other {
                    Ok(Err(e)) => Err(e),
                    _ => Err("日志分块读取超时，原始文件不完整；请重新连接".into()),
                }
            }
        }
    }
    async fn read_sessions(&mut self) -> Result<SessionList> {
        let header = self.exchange("sessions", "UWSESSIONS ", 10).await?;
        let (count, truncated) = parse_sessions_header(&header).inspect_err(|_| {
            self.faulted = true;
        })?;
        let result = timeout(Duration::from_secs(10), async {
            let mut sessions = Vec::with_capacity(count);
            let mut prev_end = 0u32;
            for _ in 0..count {
                let line = self.line().await?;
                let item = parse_session_line(&line)?;
                if item.start < prev_end {
                    return Err("设备会话地址顺序重叠或倒序".into());
                }
                prev_end = item.end;
                sessions.push(item);
            }
            let end_line = self.line().await?;
            if end_line != "UWSESSIONS END" {
                return Err(format!("设备会话列表结束标记异常：{end_line}"));
            }
            Ok::<_, String>(SessionList {
                sessions,
                truncated,
            })
        })
        .await;
        match result {
            Ok(Ok(list)) => Ok(list),
            other => {
                self.faulted = true;
                match other {
                    Ok(Err(e)) => Err(e),
                    _ => Err("读取设备会话列表超时；已断开，请重新连接".into()),
                }
            }
        }
    }
}

pub struct Simulator {
    parameters: Parameters,
    status: DeviceStatus,
    time_anchor: Option<(u64, Instant)>,
    log: Vec<u8>,
    started: Instant,
}
fn sim_rotate_inverse(roll: f64, pitch: f64, yaw: f64, v: [f64; 3]) -> [f64; 3] {
    let (cr, sr) = (roll.cos(), roll.sin());
    let (cp, sp) = (pitch.cos(), pitch.sin());
    let (cy, sy) = (yaw.cos(), yaw.sin());
    // R^T = Rx(-roll) * Ry(-pitch) * Rz(-yaw)
    let x1 = cy * v[0] + sy * v[1];
    let y1 = -sy * v[0] + cy * v[1];
    let z1 = v[2];
    let x2 = cp * x1 - sp * z1;
    let y2 = y1;
    let z2 = sp * x1 + cp * z1;
    [x2, cr * y2 + sr * z2, -sr * y2 + cr * z2]
}
impl Simulator {
    fn live_sensors(&self) -> SensorSnapshot {
        let elapsed = self.started.elapsed().as_secs_f64();
        let cycle = elapsed % 18.0;
        let depth_m = if cycle < 2.0 {
            0.0
        } else if cycle < 13.0 {
            let u = (cycle - 2.0) / 11.0;
            4.5 * (0.5 - 0.5 * (std::f64::consts::PI * u).cos())
        } else if cycle < 15.0 {
            4.5
        } else {
            let u = (cycle - 15.0) / 3.0;
            4.5 * (0.5 + 0.5 * (std::f64::consts::PI * u).cos())
        };
        let roll = 0.32 * (elapsed * 0.85).sin();
        let pitch = 0.24 * (elapsed * 0.62).cos();
        let yaw = (elapsed * 0.35) % (2.0 * std::f64::consts::PI);
        let rd = 0.32 * 0.85 * (elapsed * 0.85).cos();
        let pd = -0.24 * 0.62 * (elapsed * 0.62).sin();
        let yd = 0.35;
        let acc_g = sim_rotate_inverse(roll, pitch, yaw, [0.0, 0.0, 1.0]);
        let rad2deg = 180.0 / std::f64::consts::PI;
        let gyro_dps = [
            (rd - yd * pitch.sin()) * rad2deg,
            (pd * roll.cos() + yd * roll.sin() * pitch.cos()) * rad2deg,
            (-pd * roll.sin() + yd * roll.cos() * pitch.cos()) * rad2deg,
        ];
        let mag_unified = sim_rotate_inverse(roll, pitch, yaw, [24.0, 0.0, -38.0]);
        // Native LIS2MDL is left-handed (-X flips into unified +X under default [-1, 2, 3]).
        let mag_ut = [-mag_unified[0], mag_unified[1], mag_unified[2]];
        let to_raw = |val: f64, lsb: f64| -> i16 {
            (val / lsb)
                .round()
                .clamp(f64::from(i16::MIN), f64::from(i16::MAX)) as i16
        };
        let acc_raw = acc_g.map(|v| to_raw(v, LIVE_ACCEL_G_PER_LSB));
        let gyro_raw = gyro_dps.map(|v| to_raw(v, LIVE_GYRO_DPS_PER_LSB));
        let mag_raw = mag_ut.map(|v| to_raw(v, LIVE_MAG_UT_PER_LSB));
        let surface_pa = self.parameters.config.surface_pa;
        let pressure_pa = surface_pa + (depth_m * 997.0 * 9.80665).round() as i32;
        SensorSnapshot {
            init_imu: 0,
            init_mag: 0,
            init_pressure: 0,
            init_flash: 0,
            read_acc: 0,
            read_gyro: 0,
            read_mag: 0,
            acc_raw,
            gyro_raw,
            mag_raw,
            acc_g: acc_raw.map(|v| f64::from(v) * LIVE_ACCEL_G_PER_LSB),
            gyro_dps: gyro_raw.map(|v| f64::from(v) * LIVE_GYRO_DPS_PER_LSB),
            mag_ut: mag_raw.map(|v| f64::from(v) * LIVE_MAG_UT_PER_LSB),
            mag_fresh: true,
            pressure_pa,
            temperature_c: 21.4 - depth_m * 0.12,
            surface_pa,
            simulated: true,
        }
    }
}
pub enum Device {
    Serial(Wire),
    Simulated(Simulator),
}
impl Device {
    pub async fn connect(port: &str, simulated: bool) -> Result<(Self, Connection)> {
        let mut device = if simulated {
            let log = zjc_log::demo_log();
            let end = log.len() as u32;
            Self::Simulated(Simulator {
                parameters: Parameters {
                    config: Config::default(),
                    persisted: false,
                },
                status: DeviceStatus {
                    end,
                    session: 2,
                    ..Default::default()
                },
                time_anchor: None,
                log,
                started: Instant::now(),
            })
        } else {
            if port.trim().is_empty() || port.len() > 256 {
                return Err("请选择或输入串口".into());
            }
            let mut link = Link::serial(port, SERIAL_BAUD)
                .await
                .map_err(|e| format!("打开串口失败：{e}"))?;
            // Discard stale bytes buffered by USB-UART/DAPLink before handshake.
            while let Ok(Ok(_)) = timeout(Duration::from_millis(50), link.receive()).await {}
            Self::Serial(Wire::new(link))
        };
        let result = async {
            if let Self::Serial(wire) = &mut device {
                let line = wire.exchange("info", "UWREC ", 120).await?;
                if !line.starts_with("UWREC 1 ") || number(&line, "log_limit")? != LOG_LIMIT {
                    return Err("设备型号、协议版本或 Flash 布局不匹配，请更新配套固件".into());
                }
            }
            let parameters = device.parameters().await?;
            let status = device.status().await?;
            let time_status = device.time_status().await?;
            let sessions = if status.state == "idle" {
                device.list_sessions().await?
            } else {
                SessionList::default()
            };
            Ok(Connection {
                parameters,
                status,
                time_status,
                sessions,
                simulated,
            })
        }
        .await;
        match result {
            Ok(info) => Ok((device, info)),
            Err(e) => {
                device.close().await;
                Err(e)
            }
        }
    }
    pub fn faulted(&self) -> bool {
        matches!(self, Self::Serial(w) if w.faulted)
    }
    pub async fn close(self) {
        if let Self::Serial(wire) = self {
            let _ = wire.link.close().await;
        }
    }
    pub async fn time_status(&mut self) -> Result<TimeStatus> {
        match self {
            Self::Simulated(sim) => {
                Ok(sim
                    .time_anchor
                    .map_or(TimeStatus::default(), |(utc_ms, at)| TimeStatus {
                        valid: true,
                        utc_ms: Some(utc_ms + at.elapsed().as_millis() as u64),
                    }))
            }
            Self::Serial(wire) => {
                let line = wire.exchange("time", "UWTIME ", 4).await?;
                parse_time_status(&line).inspect_err(|_| wire.faulted = true)
            }
        }
    }
    pub async fn sync_time(&mut self) -> Result<TimeStatus> {
        self.require_idle().await?;
        let utc_ms = u64::try_from(
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map_err(|_| "主机 UTC 时间无效")?
                .as_millis(),
        )
        .map_err(|_| "主机 UTC 时间超出支持范围")?;
        if !(UTC_MIN_MS..UTC_MAX_MS_EXCLUSIVE).contains(&utc_ms) {
            return Err("主机 UTC 时间须位于 2020–2099 年，请先校准电脑时钟".into());
        }
        match self {
            Self::Simulated(sim) => sim.time_anchor = Some((utc_ms, Instant::now())),
            Self::Serial(wire) => {
                let line = wire
                    .exchange(&format!("time set {utc_ms}"), "UWTIME ", 4)
                    .await?;
                let acknowledged = parse_time_status(&line).inspect_err(|_| wire.faulted = true)?;
                if !acknowledged.valid
                    || acknowledged
                        .utc_ms
                        .is_none_or(|actual| actual.abs_diff(utc_ms) > 3000)
                {
                    wire.faulted = true;
                    return Err("设备 UTC 校准应答与主机时间不一致".into());
                }
            }
        }
        let readback = self.time_status().await?;
        let now_ms = u64::try_from(
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map_err(|_| "主机 UTC 时间无效")?
                .as_millis(),
        )
        .map_err(|_| "主机 UTC 时间超出支持范围")?;
        if !readback.valid
            || readback
                .utc_ms
                .is_none_or(|actual| actual.abs_diff(now_ms) > 3000)
        {
            if let Self::Serial(wire) = self {
                wire.faulted = true;
            }
            return Err("设备 UTC 校准回读与主机时间不一致".into());
        }
        Ok(readback)
    }
    pub async fn parameters(&mut self) -> Result<Parameters> {
        match self {
            Self::Simulated(sim) => Ok(sim.parameters),
            Self::Serial(wire) => {
                let line = wire.exchange("config", "UWCONFIG ", 4).await?;
                let result = parse_parameters(&line);
                match result {
                    Ok(params) => {
                        wire.surface_pa = params.config.surface_pa;
                        Ok(params)
                    }
                    Err(err) => {
                        wire.faulted = true;
                        Err(err)
                    }
                }
            }
        }
    }
    pub async fn sensors(&mut self) -> Result<SensorSnapshot> {
        match self {
            Self::Simulated(sim) => Ok(sim.live_sensors()),
            Self::Serial(wire) => {
                let line = wire.exchange("sensors", "init ", 2).await?;
                let result = parse_sensors(&line, wire.surface_pa);
                if result.is_err() {
                    wire.faulted = true;
                }
                result
            }
        }
    }
    pub async fn status(&mut self) -> Result<DeviceStatus> {
        match self {
            Self::Simulated(sim) => Ok(sim.status.clone()),
            Self::Serial(wire) => {
                let line = wire.exchange("status", "state=", 4).await?;
                let result = parse_status(&line);
                if result.is_err() {
                    wire.faulted = true;
                }
                result
            }
        }
    }
    async fn require_idle(&mut self) -> Result<()> {
        if self.status().await?.state != "idle" {
            return Err("请先停止记录并等待设备空闲".into());
        }
        Ok(())
    }
    pub async fn write(&mut self, config: Config) -> Result<Parameters> {
        config.validate()?;
        self.require_idle().await?;
        match self {
            Self::Simulated(sim) => {
                sim.parameters.config = config;
                sim.parameters.persisted = false;
            }
            Self::Serial(wire) => {
                let line = wire
                    .exchange(
                        &format!(
                            "config set {} {} {}",
                            config.duration_s,
                            u8::from(config.autostart),
                            config.surface_pa
                        ),
                        "UWCONFIG ",
                        4,
                    )
                    .await?;
                let acknowledged = parse_parameters(&line).inspect_err(|_| wire.faulted = true)?;
                if acknowledged.config != config {
                    wire.faulted = true;
                    return Err("配置写入应答不一致".into());
                }
            }
        }
        let readback = self.parameters().await?;
        if readback.config != config {
            if let Self::Serial(wire) = self {
                wire.faulted = true;
            }
            return Err("配置回读不一致，请重新读取".into());
        }
        Ok(readback)
    }
    pub async fn save(&mut self) -> Result<Parameters> {
        self.require_idle().await?;
        let before = self.parameters().await?;
        match self {
            Self::Simulated(sim) => sim.parameters.persisted = true,
            Self::Serial(wire) => {
                let line = wire.exchange("config save", "UWCONFIG ", 6).await?;
                let acknowledged = parse_parameters(&line).inspect_err(|_| wire.faulted = true)?;
                if !acknowledged.persisted || acknowledged.config != before.config {
                    wire.faulted = true;
                    return Err("设备未确认配置已保存".into());
                }
            }
        }
        let after = self.parameters().await?;
        if after.config != before.config || !after.persisted {
            if let Self::Serial(wire) = self {
                wire.faulted = true;
            }
            return Err("保存后的配置回读校验失败".into());
        }
        Ok(after)
    }
    pub async fn control(&mut self, action: &str) -> Result<ControlResult> {
        if !matches!(action, "start" | "stop" | "zero") {
            return Err("不支持的设备操作".into());
        }
        if action != "stop" {
            self.require_idle().await?;
        }
        let message = match self {
            Self::Simulated(sim) => {
                match action {
                    "start" => {
                        sim.status.state = "recording/draining".into();
                        sim.status.session += 1;
                    }
                    "stop" => sim.status.state = "idle".into(),
                    _ => {
                        sim.parameters.config.surface_pa = 101325;
                        sim.parameters.persisted = false;
                    }
                }
                format!("模拟操作 {action} 已完成；不控制真实硬件")
            }
            Self::Serial(wire) => wire.exchange(action, "OK ", 4).await?,
        };
        Ok(ControlResult {
            message,
            status: self.status().await?,
            parameters: self.parameters().await?,
        })
    }
    pub async fn list_sessions(&mut self) -> Result<SessionList> {
        self.require_idle().await?;
        match self {
            Self::Simulated(sim) => Ok(SessionList {
                sessions: zjc_log::index_sessions(&sim.log)
                    .into_iter()
                    .map(|s| DeviceSession {
                        id: s.id,
                        start: s.start,
                        end: s.end,
                        records: s.records,
                        complete: s.complete,
                        utc_ms: s.utc_ms,
                    })
                    .collect(),
                truncated: false,
            }),
            Self::Serial(wire) => wire.read_sessions().await,
        }
    }
    pub async fn download(&mut self, progress: impl FnMut(usize, usize)) -> Result<Vec<u8>> {
        self.download_ranges(None, progress).await
    }
    pub async fn download_sessions(
        &mut self,
        session_ids: &[u32],
        progress: impl FnMut(usize, usize),
    ) -> Result<Vec<u8>> {
        if session_ids.is_empty() {
            return Err("请至少选择一组数据".into());
        }
        let list = self.list_sessions().await?;
        let mut ranges = Vec::new();
        for item in &list.sessions {
            if session_ids.contains(&item.id) {
                ranges.push(DownloadRange {
                    start: item.start,
                    end: item.end,
                });
            }
        }
        for id in session_ids {
            if !list.sessions.iter().any(|item| item.id == *id) {
                return Err(format!("设备中不存在会话 {id}，请先刷新会话列表"));
            }
        }
        self.download_ranges(Some(&ranges), progress).await
    }
    pub async fn download_ranges(
        &mut self,
        ranges: Option<&[DownloadRange]>,
        mut progress: impl FnMut(usize, usize),
    ) -> Result<Vec<u8>> {
        self.require_idle().await?;
        let status = self.status().await?;
        let plan: Vec<DownloadRange> = match ranges {
            None => {
                if status.end == 0 {
                    progress(0, 0);
                    return Ok(Vec::new());
                }
                vec![DownloadRange {
                    start: 0,
                    end: status.end,
                }]
            }
            Some(list) => {
                if list.is_empty() {
                    return Err("下载范围不能为空".into());
                }
                for range in list {
                    if range.start >= range.end
                        || range.end > status.end
                        || range.end > LOG_LIMIT
                        || range.start % 256 != 0
                        || range.end % 256 != 0
                    {
                        return Err("下载范围无效、越界或未按 256 字节对齐".into());
                    }
                }
                list.to_vec()
            }
        };
        let total: usize = plan.iter().map(|r| (r.end - r.start) as usize).sum();
        progress(0, total);
        match self {
            Self::Simulated(sim) => {
                let mut data = Vec::with_capacity(total);
                for range in &plan {
                    let start = range.start as usize;
                    let end = (range.end as usize).min(sim.log.len());
                    if start < end {
                        data.extend_from_slice(&sim.log[start..end]);
                    }
                }
                progress(data.len(), total);
                Ok(data)
            }
            Self::Serial(wire) => {
                let mut data = Vec::with_capacity(total);
                for range in &plan {
                    let mut address = range.start;
                    while address < range.end {
                        let size = CHUNK.min(range.end - address);
                        let line = wire
                            .exchange(&format!("dump {address} {size}"), "UWDUMP ", 4)
                            .await?;
                        let expected = format!("UWDUMP {address} {size}");
                        if line != expected {
                            wire.faulted = true;
                            return Err("日志块地址或长度不匹配".into());
                        }
                        data.extend(wire.binary(size as usize).await?);
                        address += size;
                        progress(data.len(), total);
                    }
                }
                Ok(data)
            }
        }
    }
    pub async fn clear_logs(
        &mut self,
        mut progress: impl FnMut(usize, usize),
    ) -> Result<DeviceStatus> {
        self.require_idle().await?;
        match self {
            Self::Simulated(sim) => {
                let total = sim.log.len();
                progress(0, total);
                sim.log.clear();
                sim.status.end = 0;
                sim.status.session = 0;
                sim.status.committed = 0;
                sim.status.queued = 0;
                sim.status.dropped = 0;
                sim.status.fifo_loss = 0;
                sim.status.io_errors = 0;
                sim.status.error = 0;
                progress(total, total);
                Ok(sim.status.clone())
            }
            Self::Serial(wire) => {
                let ack = wire.exchange("clear YES", "UWCLEAR ", 6).await?;
                let total = parse_clear_ack(&ack).inspect_err(|_| wire.faulted = true)?;
                progress(0, total as usize);
                if total > 0 {
                    let deadline = Instant::now() + Duration::from_secs(300);
                    loop {
                        let line = wire.exchange("status", "state=", 6).await?;
                        let st = parse_status(&line).inspect_err(|_| wire.faulted = true)?;
                        match st.state.as_str() {
                            "erasing" => {
                                let erased = (total as usize).saturating_sub(st.end as usize);
                                progress(erased, total as usize);
                                if Instant::now() >= deadline {
                                    wire.faulted = true;
                                    return Err("清空设备数据超时；请检查供电后重新连接".into());
                                }
                                tokio::time::sleep(Duration::from_millis(250)).await;
                            }
                            "idle" => {
                                if st.error != 0 || st.end != 0 {
                                    return Err(
                                        "设备数据清空未完成或存储发生错误，请检查设备状态".into()
                                    );
                                }
                                progress(total as usize, total as usize);
                                return Ok(st);
                            }
                            _ => {
                                wire.faulted = true;
                                return Err("清空期间设备返回异常状态".into());
                            }
                        }
                    }
                } else {
                    let line = wire.exchange("status", "state=", 4).await?;
                    let st = parse_status(&line).inspect_err(|_| wire.faulted = true)?;
                    if st.state != "idle" || st.error != 0 || st.end != 0 {
                        return Err("设备未处于已清空的空闲状态".into());
                    }
                    Ok(st)
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio::{
        io::{AsyncReadExt, AsyncWriteExt},
        net::TcpListener,
    };

    fn status_line() -> &'static str {
        "state=idle session=2 end=256 committed=19 queued=0 dropped=0 fifo_loss=0 io_errors=0 supply_mv=4100 error=0\r\n"
    }
    #[test]
    fn validates_config_and_protocol_fields() {
        assert!(Config::default().validate().is_ok());
        for duration_s in [0, 601, u32::MAX] {
            assert!(Config {
                duration_s,
                ..Default::default()
            }
            .validate()
            .is_err());
        }
        assert!(parse_parameters(
            "UWCONFIG 1 duration_s=600 autostart=2 surface_pa=101325 persisted=1"
        )
        .is_err());
        assert!(parse_parameters(
            "UWCONFIG 2 duration_s=600 autostart=0 surface_pa=101325 persisted=1"
        )
        .is_err());
        assert!(parse_parameters(
            "UWCONFIG 1 duration_s=600 duration_s=1 autostart=0 surface_pa=101325 persisted=1"
        )
        .is_err());
        assert!(
            parse_parameters("UWCONFIG 1 duration_s=600 autostart=0 surface_pa=101325 persisted=1")
                .unwrap()
                .persisted
        );
        assert!(parse_status(&status_line().replace("end=256", "end=33550592")).is_err());
        assert!(parse_status(&status_line().replace("end=256", "end=3")).is_err());
    }
    #[test]
    fn validates_time_status_fields() {
        assert_eq!(
            parse_time_status("UWTIME 1 valid=0 utc_ms=0").unwrap(),
            TimeStatus::default()
        );
        assert_eq!(
            parse_time_status("UWTIME 1 valid=1 utc_ms=1577836800000")
                .unwrap()
                .utc_ms,
            Some(UTC_MIN_MS)
        );
        for line in [
            "UWTIME 2 valid=1 utc_ms=1577836800000",
            "UWTIME 1 valid=1 utc_ms=0",
            "UWTIME 1 valid=0 utc_ms=1577836800000",
            "UWTIME 1 valid=2 utc_ms=1577836800000",
            "UWTIME 1 valid=1 utc_ms=4102444800000",
            "UWTIME 1 valid=1 utc_ms=1577836800000 extra=1",
            "UWTIME 1 valid=1 valid=1 utc_ms=1577836800000",
            "UWTIME 1 valid=1 utc_ms=invalid",
        ] {
            assert!(parse_time_status(line).is_err(), "{line}");
        }
    }
    #[tokio::test]
    async fn simulator_time_is_explicit_and_idle_only() {
        let (mut device, info) = Device::connect("", true).await.unwrap();
        assert_eq!(info.time_status, TimeStatus::default());
        let calibrated = device.sync_time().await.unwrap();
        assert!(calibrated.valid && calibrated.utc_ms.is_some());
        device.control("start").await.unwrap();
        assert!(device.sync_time().await.is_err());
        device.control("stop").await.unwrap();
        device.close().await;
        let (_, reconnect) = Device::connect("", true).await.unwrap();
        assert_eq!(reconnect.time_status, TimeStatus::default());
    }
    #[tokio::test]
    async fn serial_time_set_is_checked_with_independent_readback() {
        use tokio::io::{AsyncBufReadExt, BufReader};
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (stream, _) = listener.accept().await.unwrap();
            let (reader, mut writer) = stream.into_split();
            let mut reader = BufReader::new(reader);
            let mut line = String::new();
            for expected in ["status", "time set ", "time"] {
                line.clear();
                reader.read_line(&mut line).await.unwrap();
                assert!(line.starts_with(expected), "{line}");
                let response = if expected == "status" {
                    status_line().to_string()
                } else {
                    format!(
                        "UWTIME 1 valid=1 utc_ms={}\r\n",
                        line.strip_prefix("time set ")
                            .and_then(|s| s.trim().parse::<u64>().ok())
                            .unwrap_or(UTC_MIN_MS)
                    )
                };
                if expected == "time" {
                    writer
                        .write_all(b"UWTIME 1 valid=1 utc_ms=1577836800000\r\n")
                        .await
                        .unwrap();
                } else {
                    writer.write_all(response.as_bytes()).await.unwrap();
                }
            }
        });
        let mut device = Device::Serial(Wire::new(Link::tcp(&address.to_string()).await.unwrap()));
        assert!(device.sync_time().await.is_err());
        assert!(device.faulted());
        device.close().await;
        server.await.unwrap();
    }
    #[tokio::test]
    async fn serial_time_set_rejects_stale_acknowledgement() {
        use tokio::io::{AsyncBufReadExt, BufReader};
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (stream, _) = listener.accept().await.unwrap();
            let (reader, mut writer) = stream.into_split();
            let mut reader = BufReader::new(reader);
            let mut line = String::new();
            reader.read_line(&mut line).await.unwrap();
            writer.write_all(status_line().as_bytes()).await.unwrap();
            line.clear();
            reader.read_line(&mut line).await.unwrap();
            assert!(line.starts_with("time set "));
            writer
                .write_all(b"UWTIME 1 valid=1 utc_ms=1577836800000\r\n")
                .await
                .unwrap();
        });
        let mut device = Device::Serial(Wire::new(Link::tcp(&address.to_string()).await.unwrap()));
        assert!(device.sync_time().await.is_err());
        assert!(device.faulted());
        device.close().await;
        server.await.unwrap();
    }
    #[tokio::test]
    async fn serial_time_sync_accepts_fresh_readback() {
        use tokio::io::{AsyncBufReadExt, BufReader};
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (stream, _) = listener.accept().await.unwrap();
            let (reader, mut writer) = stream.into_split();
            let mut reader = BufReader::new(reader);
            let mut line = String::new();
            reader.read_line(&mut line).await.unwrap();
            assert_eq!(line, "status\n");
            writer.write_all(status_line().as_bytes()).await.unwrap();
            line.clear();
            reader.read_line(&mut line).await.unwrap();
            let utc_ms: u64 = line
                .strip_prefix("time set ")
                .unwrap()
                .trim()
                .parse()
                .unwrap();
            let response = format!("UWTIME 1 valid=1 utc_ms={utc_ms}\r\n");
            writer.write_all(response.as_bytes()).await.unwrap();
            line.clear();
            reader.read_line(&mut line).await.unwrap();
            assert_eq!(line, "time\n");
            writer.write_all(response.as_bytes()).await.unwrap();
        });
        let mut device = Device::Serial(Wire::new(Link::tcp(&address.to_string()).await.unwrap()));
        assert!(device.sync_time().await.unwrap().valid);
        assert!(!device.faulted());
        device.close().await;
        server.await.unwrap();
    }
    #[tokio::test]
    async fn fragmented_text_and_binary_with_newlines() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (mut stream, _) = listener.accept().await.unwrap();
            let mut command = [0; 16];
            stream.read(&mut command).await.unwrap();
            stream.write_all(b"READY: test\r\nUWD").await.unwrap();
            tokio::task::yield_now().await;
            stream.write_all(b"UMP 0 6\r\n\0\r\n\xffxy").await.unwrap();
        });
        let mut wire = Wire::new(Link::tcp(&address.to_string()).await.unwrap());
        assert_eq!(
            wire.exchange("dump 0 6", "UWDUMP ", 1).await.unwrap(),
            "UWDUMP 0 6"
        );
        assert_eq!(wire.binary(6).await.unwrap(), b"\0\r\n\xffxy");
        server.await.unwrap();
    }
    #[tokio::test]
    async fn short_binary_faults_session() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (mut stream, _) = listener.accept().await.unwrap();
            stream.write_all(b"ab").await.unwrap();
        });
        let mut wire = Wire::new(Link::tcp(&address.to_string()).await.unwrap());
        assert!(wire.binary(256).await.is_err());
        assert!(wire.faulted);
        server.await.unwrap();
    }
    #[tokio::test]
    async fn unexpected_response_is_not_reused() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (mut stream, _) = listener.accept().await.unwrap();
            let mut command = [0; 32];
            stream.read(&mut command).await.unwrap();
            stream.write_all(b"OK unrelated\r\n").await.unwrap();
        });
        let mut wire = Wire::new(Link::tcp(&address.to_string()).await.unwrap());
        assert!(wire.exchange("config", "UWCONFIG ", 1).await.is_err());
        assert!(wire.faulted);
        server.await.unwrap();
    }
    #[tokio::test]
    async fn simulator_configuration_and_recording() {
        let (mut device, info) = Device::connect("", true).await.unwrap();
        assert!(info.simulated);
        let config = Config {
            duration_s: 12,
            ..Default::default()
        };
        assert_eq!(device.write(config).await.unwrap().config, config);
        assert!(device.save().await.unwrap().persisted);
        device.control("start").await.unwrap();
        assert!(device.write(Config::default()).await.is_err());
        assert!(device.download(|_, _| {}).await.is_err());
        device.control("stop").await.unwrap();
        let bytes = device.download(|_, _| {}).await.unwrap();
        assert!(!bytes.is_empty());
    }
    #[tokio::test]
    async fn real_protocol_configuration_readback_and_chunked_dump() {
        use tokio::io::{AsyncBufReadExt, BufReader};
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let expected = zjc_log::demo_log();
        let log = expected.clone();
        let server = tokio::spawn(async move {
            let (stream, _) = listener.accept().await.unwrap();
            let (read, mut write) = stream.into_split();
            let mut reader = BufReader::new(read);
            let mut line = String::new();
            let mut config = Config::default();
            let mut saved = false;
            loop {
                line.clear();
                if reader.read_line(&mut line).await.unwrap() == 0 {
                    break;
                }
                let command = line.trim();
                if command == "status" {
                    write
                        .write_all(
                            status_line()
                                .replace("end=256", &format!("end={}", log.len()))
                                .as_bytes(),
                        )
                        .await
                        .unwrap();
                } else if command.starts_with("dump ") {
                    let numbers: Vec<usize> = command
                        .split_whitespace()
                        .skip(1)
                        .map(|v| v.parse().unwrap())
                        .collect();
                    let (address, size) = (numbers[0], numbers[1]);
                    assert!(size <= CHUNK as usize);
                    write
                        .write_all(format!("UWDUMP {address} {size}\r\n").as_bytes())
                        .await
                        .unwrap();
                    for fragment in log[address..address + size].chunks(137) {
                        write.write_all(fragment).await.unwrap();
                    }
                } else {
                    if command.starts_with("config set ") {
                        let numbers: Vec<u32> = command
                            .split_whitespace()
                            .skip(2)
                            .map(|v| v.parse().unwrap())
                            .collect();
                        config = Config {
                            duration_s: numbers[0],
                            autostart: numbers[1] == 1,
                            surface_pa: numbers[2] as i32,
                        };
                    } else if command == "config save" {
                        saved = true;
                    } else {
                        assert_eq!(command, "config");
                    }
                    write.write_all(format!("UWCONFIG 1 duration_s={} autostart={} surface_pa={} persisted={}\r\n", config.duration_s, u8::from(config.autostart), config.surface_pa, u8::from(saved)).as_bytes()).await.unwrap();
                }
            }
        });
        let mut device = Device::Serial(Wire::new(Link::tcp(&address.to_string()).await.unwrap()));
        let config = Config {
            duration_s: 123,
            autostart: true,
            surface_pa: 100123,
        };
        assert_eq!(device.write(config).await.unwrap().config, config);
        assert!(device.save().await.unwrap().persisted);
        let mut received = Vec::new();
        assert_eq!(
            device
                .download(|n, total| {
                    assert_eq!(total, expected.len());
                    received.push(n);
                })
                .await
                .unwrap(),
            expected
        );
        assert!(received.len() > 2);
        assert_eq!(received.last().copied(), Some(expected.len()));
        device.close().await;
        server.await.unwrap();
    }
    #[tokio::test]
    async fn timeout_faults_and_device_rejection_does_not() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (mut stream, _) = listener.accept().await.unwrap();
            let mut command = [0; 32];
            stream.read(&mut command).await.unwrap();
            stream.write_all(b"ERR busy\r\n").await.unwrap();
            stream.read(&mut command).await.unwrap();
            stream.read(&mut command).await.unwrap();
        });
        let mut wire = Wire::new(Link::tcp(&address.to_string()).await.unwrap());
        assert!(wire.exchange("start", "OK ", 1).await.is_err());
        assert!(!wire.faulted);
        assert!(wire.exchange("status", "state=", 1).await.is_err());
        assert!(wire.faulted);
        wire.link.close().await.unwrap();
        server.await.unwrap();
    }
    #[tokio::test]
    async fn oversized_line_is_rejected() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (mut stream, _) = listener.accept().await.unwrap();
            let mut command = [0; 32];
            stream.read(&mut command).await.unwrap();
            stream.write_all(&[b'x'; 1025]).await.unwrap();
        });
        let mut wire = Wire::new(Link::tcp(&address.to_string()).await.unwrap());
        assert!(wire.exchange("config", "UWCONFIG ", 1).await.is_err());
        assert!(wire.faulted);
        server.await.unwrap();
    }
    #[test]
    fn validates_sessions_and_clear_protocol() {
        assert_eq!(
            parse_sessions_header("UWSESSIONS 1 count=2 truncated=0").unwrap(),
            (2, false)
        );
        assert_eq!(
            parse_sessions_header("UWSESSIONS 1 count=0 truncated=1").unwrap(),
            (0, true)
        );
        for bad in [
            "UWSESSIONS 2 count=1 truncated=0",
            "UWSESSIONS 1 count=257 truncated=0",
            "UWSESSIONS 1 count=1 truncated=2",
            "UWSESSIONS 1 count=1",
        ] {
            assert!(parse_sessions_header(bad).is_err(), "{bad}");
        }
        let s = parse_session_line(
            "UWSESSION id=2 start=49152 end=98304 records=3600 complete=1 utc_valid=1 utc_ms=1793059200000",
        )
        .unwrap();
        assert_eq!(s.id, 2);
        assert_eq!(s.start, 49152);
        assert_eq!(s.end, 98304);
        assert_eq!(s.records, 3600);
        assert!(s.complete);
        assert_eq!(s.utc_ms, Some(1_793_059_200_000));
        for bad in [
            "UWSESSION id=0 start=0 end=256 records=1 complete=1 utc_valid=0 utc_ms=0",
            "UWSESSION id=1 start=256 end=256 records=1 complete=1 utc_valid=0 utc_ms=0",
            "UWSESSION id=1 start=1 end=256 records=1 complete=1 utc_valid=0 utc_ms=0",
            "UWSESSION id=1 start=0 end=256 records=1 complete=1 utc_valid=0 utc_ms=123",
            "UWSESSION id=1 start=0 end=256 records=1 complete=1 utc_valid=1 utc_ms=0",
        ] {
            assert!(parse_session_line(bad).is_err(), "{bad}");
        }
        assert_eq!(parse_clear_ack("UWCLEAR 1 bytes=0").unwrap(), 0);
        assert_eq!(parse_clear_ack("UWCLEAR 1 bytes=4096").unwrap(), 4096);
        assert!(parse_clear_ack("UWCLEAR 1 bytes=256").is_err());
        assert!(parse_clear_ack("UWCLEAR 2 bytes=4096").is_err());
    }
    #[tokio::test]
    async fn simulator_selective_download_and_clear_preserves_config() {
        let (mut device, info) = Device::connect("", true).await.unwrap();
        assert_eq!(info.sessions.sessions.len(), 2);
        let s2 = &info.sessions.sessions[1];
        let only_s2 = device.download_sessions(&[s2.id], |_, _| {}).await.unwrap();
        assert_eq!(only_s2.len(), (s2.end - s2.start) as usize);
        let view = zjc_log::decode(&only_s2, 997.0, None).unwrap();
        assert_eq!(view.sessions, vec![2]);

        let custom = Config {
            duration_s: 90,
            autostart: true,
            surface_pa: 100500,
        };
        device.write(custom).await.unwrap();
        device.save().await.unwrap();

        let mut progress_steps = Vec::new();
        let after = device
            .clear_logs(|done, total| progress_steps.push((done, total)))
            .await
            .unwrap();
        assert_eq!(after.end, 0);
        assert_eq!(after.session, 0);
        assert_eq!(
            progress_steps.last().unwrap().0,
            progress_steps.last().unwrap().1
        );
        assert!(device.list_sessions().await.unwrap().sessions.is_empty());
        // Config must remain persisted after log clear.
        let params = device.parameters().await.unwrap();
        assert_eq!(params.config, custom);
        assert!(params.persisted);
    }
    #[tokio::test]
    async fn real_protocol_selective_session_download_and_clear() {
        use tokio::io::{AsyncBufReadExt, BufReader};
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let demo = zjc_log::demo_log();
        let indexed = zjc_log::index_sessions(&demo);
        assert_eq!(indexed.len(), 2);
        let s2 = indexed[1].clone();
        let demo_for_server = demo.clone();
        let indexed_for_server = indexed.clone();
        let server = tokio::spawn(async move {
            let (stream, _) = listener.accept().await.unwrap();
            let (read, mut write) = stream.into_split();
            let mut reader = BufReader::new(read);
            let mut line = String::new();
            let mut cleared = false;
            let mut erase_polls = 0u32;
            let mut dump_addresses = Vec::new();
            loop {
                line.clear();
                if reader.read_line(&mut line).await.unwrap() == 0 {
                    break;
                }
                let cmd = line.trim();
                if cmd == "status" {
                    let resp = if erase_polls > 0 {
                        erase_polls -= 1;
                        if erase_polls == 0 {
                            cleared = true;
                            write.write_all(b"CLEARED\r\n").await.unwrap();
                            status_line()
                                .replace("session=2", "session=0")
                                .replace("end=256", "end=0")
                        } else {
                            status_line()
                                .replace("state=idle", "state=erasing")
                                .replace("end=256", "end=49152")
                        }
                    } else if cleared {
                        status_line()
                            .replace("session=2", "session=0")
                            .replace("end=256", "end=0")
                    } else {
                        status_line().replace("end=256", &format!("end={}", demo_for_server.len()))
                    };
                    write.write_all(resp.as_bytes()).await.unwrap();
                } else if cmd == "sessions" {
                    let list = if cleared {
                        Vec::new()
                    } else {
                        indexed_for_server.clone()
                    };
                    write
                        .write_all(
                            format!("UWSESSIONS 1 count={} truncated=0\r\n", list.len()).as_bytes(),
                        )
                        .await
                        .unwrap();
                    for item in list {
                        let (uv, um) = item.utc_ms.map_or((0, 0), |v| (1, v));
                        write
                            .write_all(
                                format!(
                                    "UWSESSION id={} start={} end={} records={} complete={} utc_valid={} utc_ms={}\r\n",
                                    item.id,
                                    item.start,
                                    item.end,
                                    item.records,
                                    u8::from(item.complete),
                                    uv,
                                    um
                                )
                                .as_bytes(),
                            )
                            .await
                            .unwrap();
                    }
                    write.write_all(b"UWSESSIONS END\r\n").await.unwrap();
                } else if cmd.starts_with("dump ") {
                    let nums: Vec<usize> = cmd
                        .split_whitespace()
                        .skip(1)
                        .map(|v| v.parse().unwrap())
                        .collect();
                    let (addr, size) = (nums[0], nums[1]);
                    dump_addresses.push((addr, size));
                    write
                        .write_all(format!("UWDUMP {addr} {size}\r\n").as_bytes())
                        .await
                        .unwrap();
                    write
                        .write_all(&demo_for_server[addr..addr + size])
                        .await
                        .unwrap();
                } else if cmd == "clear YES" {
                    let total = ((demo_for_server.len() + 4095) & !4095) as u32;
                    erase_polls = 2;
                    write
                        .write_all(format!("UWCLEAR 1 bytes={total}\r\n").as_bytes())
                        .await
                        .unwrap();
                } else {
                    panic!("unexpected command: {cmd}");
                }
            }
            dump_addresses
        });

        let mut device = Device::Serial(Wire::new(Link::tcp(&address.to_string()).await.unwrap()));
        let sessions = device.list_sessions().await.unwrap();
        assert_eq!(sessions.sessions.len(), 2);

        let data = device.download_sessions(&[2], |_, _| {}).await.unwrap();
        assert_eq!(data, demo[s2.start as usize..s2.end as usize]);
        let view = zjc_log::decode(&data, 997.0, None).unwrap();
        assert_eq!(view.sessions, vec![2]);

        let mut clear_progress = Vec::new();
        let after = device
            .clear_logs(|done, total| clear_progress.push((done, total)))
            .await
            .unwrap();
        assert_eq!(after.state, "idle");
        assert_eq!(after.end, 0);
        assert!(clear_progress.len() >= 3);
        assert!(device.list_sessions().await.unwrap().sessions.is_empty());

        device.close().await;
        let dumps = server.await.unwrap();
        // Must ONLY have requested bytes within session 2's range!
        assert!(!dumps.is_empty());
        assert!(dumps
            .iter()
            .all(|(addr, size)| *addr >= s2.start as usize && addr + size <= s2.end as usize));
    }
    #[tokio::test]
    async fn malformed_sessions_trailer_faults_connection() {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (mut stream, _) = listener.accept().await.unwrap();
            let mut buf = [0u8; 64];
            let _ = stream.read(&mut buf).await.unwrap();
            stream
                .write_all(
                    b"UWSESSIONS 1 count=1 truncated=0\r\nUWSESSION id=1 start=0 end=256 records=1 complete=1 utc_valid=0 utc_ms=0\r\nWRONG END\r\n",
                )
                .await
                .unwrap();
        });
        let mut wire = Wire::new(Link::tcp(&address.to_string()).await.unwrap());
        assert!(wire.read_sessions().await.is_err());
        assert!(wire.faulted);
        server.await.unwrap();
    }
    #[test]
    fn parses_and_validates_live_sensors_line() {
        let line = "init imu=0 mag=0 pressure=0 flash=0; read=0/0/0 acc=0,-2048,2048 gyro=164,-82,0 mag=160,0,-253 fresh=1 pressure_pa=111102 temp_centi=2145";
        let snap = parse_sensors(line, 101325).unwrap();
        assert_eq!(snap.init_imu, 0);
        assert_eq!(snap.read_acc, 0);
        assert_eq!(snap.acc_raw, [0, -2048, 2048]);
        assert!((snap.acc_g[2] - 1.0).abs() < 1e-6);
        assert!((snap.mag_ut[0] - 24.0).abs() < 1e-6);
        assert!(snap.mag_fresh);
        assert_eq!(snap.pressure_pa, 111102);
        assert!((snap.temperature_c - 21.45).abs() < 1e-6);
        assert_eq!(snap.surface_pa, 101325);
        assert!(!snap.simulated);
        for bad in [
            "init imu=0 mag=0 pressure=0 flash=0",
            "init imu=0 mag=0 pressure=0 flash=0; read=0/0 acc=0,0,2048 gyro=0,0,0 mag=0,0,0 fresh=1 pressure_pa=101325 temp_centi=2100",
            "init imu=0 mag=0 pressure=0 flash=0; read=0/0/0 acc=0,0 gyro=0,0,0 mag=0,0,0 fresh=1 pressure_pa=101325 temp_centi=2100",
            "init imu=0 mag=0 pressure=0 flash=0; read=0/0/0 acc=0,0,2048 gyro=0,0,0 mag=0,0,0 fresh=2 pressure_pa=101325 temp_centi=2100",
        ] {
            assert!(parse_sensors(bad, 101325).is_err(), "{bad}");
        }
    }
    #[tokio::test]
    async fn serial_and_simulator_sensors_polling() {
        use tokio::io::{AsyncBufReadExt, BufReader};
        let (mut sim, _) = Device::connect("", true).await.unwrap();
        let snap = sim.sensors().await.unwrap();
        assert!(snap.simulated);
        assert_eq!(snap.init_imu, 0);
        assert!(snap.pressure_pa >= snap.surface_pa);
        sim.close().await;

        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let address = listener.local_addr().unwrap();
        let server = tokio::spawn(async move {
            let (stream, _) = listener.accept().await.unwrap();
            let (reader, mut writer) = stream.into_split();
            let mut reader = BufReader::new(reader);
            let mut line = String::new();
            reader.read_line(&mut line).await.unwrap();
            assert_eq!(line, "sensors\n");
            writer
                .write_all(b"init imu=0 mag=0 pressure=0 flash=0; read=0/0/0 acc=0,0,2048 ")
                .await
                .unwrap();
            tokio::task::yield_now().await;
            writer
                .write_all(
                    b"gyro=0,0,0 mag=-160,0,-253 fresh=1 pressure_pa=120900 temp_centi=2050\r\n",
                )
                .await
                .unwrap();
        });
        let mut device = Device::Serial(Wire::new(Link::tcp(&address.to_string()).await.unwrap()));
        let live = device.sensors().await.unwrap();
        assert!(!live.simulated);
        assert_eq!(live.pressure_pa, 120900);
        assert!(!device.faulted());
        device.close().await;
        server.await.unwrap();
    }
}
