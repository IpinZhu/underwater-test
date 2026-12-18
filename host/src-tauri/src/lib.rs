mod run_log;

use chrono::Local;
use serde::Serialize;
use std::{
    fs::{self, File},
    io::Write,
    path::{Path, PathBuf},
    sync::{Arc, Mutex},
};
use tauri::{
    ipc::{Channel, InvokeBody, Request},
    AppHandle, Manager, State,
};
use tokio::sync::{watch, Mutex as AsyncMutex};
use zjc_device::{
    Config, Connection, ControlResult, Device, DeviceStatus, Parameters, SensorSnapshot,
    SessionList, TimeStatus,
};
use zjc_log::{DepthSeries, LogView};

type Result<T> = std::result::Result<T, String>;
struct AppState {
    device: AsyncMutex<Option<Device>>,
    cancel: watch::Sender<u64>,
    log: Mutex<Arc<Vec<u8>>>,
    last_download_dir: Mutex<Option<PathBuf>>,
}
impl Default for AppState {
    fn default() -> Self {
        Self {
            device: AsyncMutex::new(None),
            cancel: watch::channel(0).0,
            log: Mutex::new(Arc::new(Vec::new())),
            last_download_dir: Mutex::new(None),
        }
    }
}
impl AppState {
    fn cancel(&self) {
        self.cancel
            .send_modify(|version| *version = version.wrapping_add(1));
    }
    fn log(&self) -> Result<Arc<Vec<u8>>> {
        let log = self.log.lock().map_err(|e| e.to_string())?.clone();
        if log.is_empty() {
            return Err("尚未打开或下载日志".into());
        }
        Ok(log)
    }
    fn store(&self, data: Arc<Vec<u8>>) -> Result<()> {
        *self.log.lock().map_err(|e| e.to_string())? = data;
        Ok(())
    }
}
async fn clear_fault(device: &mut Option<Device>) {
    if device.as_ref().is_some_and(Device::faulted) {
        if let Some(device) = device.take() {
            device.close().await;
        }
    }
}
async fn decode(data: Arc<Vec<u8>>, density: f64, session: Option<u32>) -> Result<LogView> {
    tokio::task::spawn_blocking(move || zjc_log::decode(&data, density, session))
        .await
        .map_err(|e| e.to_string())?
}
#[tauri::command]
async fn discover() -> Result<Vec<host_transport::Endpoint>> {
    host_transport::discover("serial")
        .await
        .map_err(|e| e.to_string())
}
#[tauri::command]
async fn connect_device(
    port: String,
    simulated: bool,
    state: State<'_, AppState>,
) -> Result<Connection> {
    let mut cancel = state.cancel.subscribe();
    let mut guard = state.device.lock().await;
    if guard.is_some() {
        return Err("请先断开当前设备".into());
    }
    let (device, info) = tokio::select! {
        result = Device::connect(&port, simulated) => result?,
        _ = cancel.changed() => return Err("连接已取消".into()),
    };
    *guard = Some(device);
    Ok(info)
}
#[tauri::command]
async fn disconnect(state: State<'_, AppState>) -> Result<()> {
    state.cancel();
    if let Some(device) = state.device.lock().await.take() {
        device.close().await;
    }
    Ok(())
}
#[tauri::command]
async fn cancel_download(state: State<'_, AppState>) -> Result<()> {
    disconnect(state).await
}
#[tauri::command]
async fn read_parameters(state: State<'_, AppState>) -> Result<Parameters> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .parameters()
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn write_parameters(params: Config, state: State<'_, AppState>) -> Result<Parameters> {
    params.validate()?;
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .write(params)
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn save_parameters(state: State<'_, AppState>) -> Result<Parameters> {
    let mut guard = state.device.lock().await;
    let result = guard.as_mut().ok_or("设备未连接；请重新连接")?.save().await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn device_status(state: State<'_, AppState>) -> Result<DeviceStatus> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .status()
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn read_sensors(state: State<'_, AppState>) -> Result<SensorSnapshot> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .sensors()
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn time_status(state: State<'_, AppState>) -> Result<TimeStatus> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .time_status()
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn sync_time(state: State<'_, AppState>) -> Result<TimeStatus> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .sync_time()
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn control(action: String, state: State<'_, AppState>) -> Result<ControlResult> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .control(&action)
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn list_sessions(state: State<'_, AppState>) -> Result<SessionList> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .list_sessions()
        .await;
    clear_fault(&mut guard).await;
    result
}
#[tauri::command]
async fn clear_device_logs(
    on_progress: Channel<Progress>,
    state: State<'_, AppState>,
) -> Result<DeviceStatus> {
    let mut guard = state.device.lock().await;
    let result = guard
        .as_mut()
        .ok_or("设备未连接；请重新连接")?
        .clear_logs(|received, total| {
            let _ = on_progress.send(Progress { received, total });
        })
        .await;
    clear_fault(&mut guard).await;
    result
}
#[derive(Clone, Serialize)]
struct Progress {
    received: usize,
    total: usize,
}
#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct DownloadResult {
    view: LogView,
    saved_path: Option<String>,
    save_warning: Option<String>,
}
fn download_scope_tag(session_ids: Option<&[u32]>) -> String {
    match session_ids {
        Some(ids) if !ids.is_empty() => {
            let mut sorted = ids.to_vec();
            sorted.sort_unstable();
            sorted.dedup();
            if sorted.len() <= 4 {
                format!(
                    "s{}",
                    sorted
                        .iter()
                        .map(u32::to_string)
                        .collect::<Vec<_>>()
                        .join("-")
                )
            } else {
                format!("s{}-and-{}more", sorted[0], sorted.len() - 1)
            }
        }
        _ => "all".into(),
    }
}
fn download_candidates(app: &AppHandle) -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    if let Ok(dir) = app.path().download_dir() {
        dirs.push(dir.join("zjc-recorder"));
    }
    if let Ok(exe) = std::env::current_exe() {
        if let Some(parent) = exe.parent() {
            dirs.push(parent.join("downloads"));
        }
    }
    if let Ok(dir) = app.path().app_data_dir() {
        dirs.push(dir.join("downloads"));
    }
    dirs
}
fn save_raw_in_dir(dir: &Path, stem: &str, data: &[u8]) -> std::io::Result<PathBuf> {
    fs::create_dir_all(dir)?;
    for attempt in 0..1000u32 {
        let name = if attempt == 0 {
            format!("{stem}.bin")
        } else {
            format!("{stem}-{attempt}.bin")
        };
        let path = dir.join(name);
        match File::create_new(&path) {
            Ok(mut file) => {
                if let Err(err) = file.write_all(data).and_then(|()| file.flush()) {
                    let _ = fs::remove_file(&path);
                    return Err(err);
                }
                return Ok(path);
            }
            Err(err) if err.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(err) => return Err(err),
        }
    }
    Err(std::io::Error::new(
        std::io::ErrorKind::AlreadyExists,
        "同名文件数量超限",
    ))
}
fn auto_save_raw(
    dirs: &[PathBuf],
    data: &[u8],
    session_ids: Option<&[u32]>,
    simulated: bool,
) -> Result<PathBuf> {
    let prefix = if simulated { "zjc-sim" } else { "zjc-log" };
    let stem = format!(
        "{prefix}-{}-{}",
        Local::now().format("%Y%m%d-%H%M%S"),
        download_scope_tag(session_ids)
    );
    let mut errors = Vec::new();
    for dir in dirs {
        match save_raw_in_dir(dir, &stem, data) {
            Ok(path) => return Ok(path),
            Err(err) => errors.push(format!("{}：{err}", dir.display())),
        }
    }
    Err(if errors.is_empty() {
        "未找到可用的本地下载目录".into()
    } else {
        errors.join("；")
    })
}
#[tauri::command]
async fn open_download_folder(app: AppHandle, state: State<'_, AppState>) -> Result<()> {
    let cached = state
        .last_download_dir
        .lock()
        .map_err(|e| e.to_string())?
        .clone();
    if let Some(dir) = cached.filter(|dir| dir.is_dir()) {
        return run_log::open_folder(&dir);
    }
    for dir in download_candidates(&app) {
        if fs::create_dir_all(&dir).is_ok() {
            return run_log::open_folder(&dir);
        }
    }
    Err("无法定位或创建默认下载目录".into())
}
#[tauri::command]
async fn download_log(
    session_ids: Option<Vec<u32>>,
    on_progress: Channel<Progress>,
    app: AppHandle,
    state: State<'_, AppState>,
) -> Result<DownloadResult> {
    let mut cancel = state.cancel.subscribe();
    let (data, simulated) = {
        let mut guard = state.device.lock().await;
        let device = guard.as_mut().ok_or("设备未连接；请重新连接")?;
        let simulated = matches!(device, Device::Simulated(_));
        let progress_cb = |received, total| {
            let _ = on_progress.send(Progress { received, total });
        };
        let result = tokio::select! {
            data = async {
                match session_ids.as_deref() {
                    Some(ids) if !ids.is_empty() => device.download_sessions(ids, progress_cb).await,
                    _ => device.download(progress_cb).await,
                }
            } => data,
            _ = cancel.changed() => Err("下载已取消，串口已关闭；设备可能仍在发送当前块，请等待一秒后重新连接".into()),
        };
        match result {
            Ok(data) => (data, simulated),
            Err(e) => {
                if let Some(device) = guard.take() {
                    device.close().await;
                }
                return Err(format!("{e}；未替换先前打开的数据"));
            }
        }
    };
    if data.is_empty() {
        return Err("设备尚无已提交的日志数据".into());
    }
    let data = Arc::new(data);
    let view = decode(data.clone(), 997.0, None).await?;
    state.store(data.clone())?;
    let dirs = download_candidates(&app);
    let ids_for_name = session_ids.clone();
    let save_outcome = tokio::task::spawn_blocking(move || {
        auto_save_raw(&dirs, &data, ids_for_name.as_deref(), simulated)
    })
    .await
    .map_err(|e| e.to_string())?;
    let (saved_path, save_warning) = match save_outcome {
        Ok(path) => {
            if let Some(parent) = path.parent() {
                if let Ok(mut guard) = state.last_download_dir.lock() {
                    *guard = Some(parent.to_path_buf());
                }
            }
            (Some(path.to_string_lossy().into_owned()), None)
        }
        Err(err) => (None, Some(err)),
    };
    Ok(DownloadResult {
        view,
        saved_path,
        save_warning,
    })
}
#[tauri::command]
async fn load_log(request: Request<'_>, state: State<'_, AppState>) -> Result<LogView> {
    let bytes = match request.body() {
        InvokeBody::Raw(bytes) if !bytes.is_empty() && bytes.len() <= zjc_log::MAX_LOG_BYTES => {
            bytes.clone()
        }
        _ => return Err("请选择有效的原始 .bin 文件，大小不超过记录区容量".into()),
    };
    let bytes = Arc::new(bytes);
    let view = decode(bytes.clone(), 997.0, None).await?;
    state.store(bytes)?;
    Ok(view)
}
#[tauri::command]
async fn view_log(
    density: f64,
    session: Option<u32>,
    state: State<'_, AppState>,
) -> Result<LogView> {
    decode(state.log()?, density, session).await
}
#[tauri::command]
async fn analysis_data(session: u32, state: State<'_, AppState>) -> Result<tauri::ipc::Response> {
    let bytes = state.log()?;
    let packet = tokio::task::spawn_blocking(move || zjc_log::analysis_packet(&bytes, session))
        .await
        .map_err(|e| e.to_string())??;
    Ok(tauri::ipc::Response::new(packet))
}
#[tauri::command]
async fn session_depth(
    density: f64,
    session: u32,
    state: State<'_, AppState>,
) -> Result<DepthSeries> {
    let bytes = state.log()?;
    tokio::task::spawn_blocking(move || zjc_log::depth_series(&bytes, density, session))
        .await
        .map_err(|e| e.to_string())?
}

#[tauri::command]
async fn export_csv(
    density: f64,
    session: Option<u32>,
    state: State<'_, AppState>,
) -> Result<bool> {
    let bytes = state.log()?;
    decode(bytes.clone(), density, session).await?;
    let Some(file) = rfd::AsyncFileDialog::new()
        .set_title("导出所选会话完整 CSV")
        .add_filter("CSV 数据", &["csv"])
        .set_file_name("experiment.csv")
        .save_file()
        .await
    else {
        return Ok(false);
    };
    let path = file.path().to_owned();
    tokio::task::spawn_blocking(move || -> Result<()> {
        let file = std::fs::File::create(path).map_err(|e| format!("创建 CSV 失败：{e}"))?;
        let mut writer = std::io::BufWriter::new(file);
        zjc_log::write_csv(&bytes, density, session, &mut writer)?;
        std::io::Write::flush(&mut writer).map_err(|e| format!("写入 CSV 失败：{e}"))
    })
    .await
    .map_err(|e| e.to_string())??;
    Ok(true)
}
#[tauri::command]
async fn save_raw(state: State<'_, AppState>) -> Result<bool> {
    let bytes = state.log()?;
    let Some(file) = rfd::AsyncFileDialog::new()
        .set_title("保存原始日志（包含全部会话与原始坏页）")
        .add_filter("原始日志", &["bin"])
        .set_file_name("experiment.bin")
        .save_file()
        .await
    else {
        return Ok(false);
    };
    let path = file.path().to_owned();
    tokio::task::spawn_blocking(move || std::fs::write(path, bytes.as_slice()))
        .await
        .map_err(|e| e.to_string())?
        .map_err(|e| format!("保存原始日志失败：{e}"))?;
    Ok(true)
}
pub fn run() {
    tauri::Builder::default()
        .manage(AppState::default())
        .setup(|app| {
            app.manage(run_log::RunLog::init(app));
            if let Some(window) = app.get_webview_window("main") {
                window.set_icon(tauri::image::Image::from_bytes(include_bytes!(
                    "../icons/128x128.png"
                ))?)?;
            }
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            discover,
            connect_device,
            disconnect,
            read_parameters,
            write_parameters,
            save_parameters,
            device_status,
            list_sessions,
            clear_device_logs,
            read_sensors,
            time_status,
            sync_time,
            control,
            download_log,
            cancel_download,
            open_download_folder,
            load_log,
            view_log,
            analysis_data,
            session_depth,
            export_csv,
            save_raw,
            run_log::log_file_path,
            run_log::append_log,
            run_log::open_log_folder
        ])
        .build(tauri::generate_context!())
        .expect("启动 ZJC Recorder 失败")
        .run(|app, event| {
            if matches!(event, tauri::RunEvent::Exit) {
                app.state::<run_log::RunLog>().finish();
            }
        });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn auto_save_raw_preserves_bytes_avoids_overwrite_and_falls_back() {
        let root = std::env::temp_dir().join(format!(
            "zjc-autosave-test-{}-{}",
            std::process::id(),
            Local::now().timestamp_nanos_opt().unwrap()
        ));
        let dir = root.join("downloads");
        let payload = b"UWPG\x01\x00test-raw-payload";

        let first = auto_save_raw(std::slice::from_ref(&dir), payload, Some(&[2]), false).unwrap();
        assert!(first.file_name().unwrap().to_string_lossy().contains("-s2"));
        assert!(first
            .file_name()
            .unwrap()
            .to_string_lossy()
            .starts_with("zjc-log-"));
        assert_eq!(fs::read(&first).unwrap(), payload);

        let second = auto_save_raw(std::slice::from_ref(&dir), payload, Some(&[2]), false).unwrap();
        assert_ne!(first, second);
        assert_eq!(fs::read(&second).unwrap(), payload);

        // Regular file cannot be used as a directory -> falls back to second candidate.
        let fallback = root.join("fallback");
        let sim_path =
            auto_save_raw(&[first.clone(), fallback.clone()], payload, None, true).unwrap();
        assert_eq!(sim_path.parent(), Some(fallback.as_path()));
        assert!(sim_path
            .file_name()
            .unwrap()
            .to_string_lossy()
            .starts_with("zjc-sim-"));
        assert!(sim_path
            .file_name()
            .unwrap()
            .to_string_lossy()
            .ends_with("-all.bin"));
        assert_eq!(fs::read(&sim_path).unwrap(), payload);

        fs::remove_dir_all(root).unwrap();
    }
}
