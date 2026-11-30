//! The live stems server (builder/live_stems_service.py) as its own background process.
//!
//! It runs beside the app's single job slot, so preparing a USB is not blocked while live stems are on; the two
//! share the separation engine through the engine's own lock. The backend is started with one request, reports
//! through `progress` lines whose stage is "live", and is stopped with the same cancel file every job uses.
use serde_json::{json, Value};
use std::{
    io::{BufRead, BufReader, Write},
    net::Ipv4Addr,
    path::PathBuf,
    process::Stdio,
    sync::{Arc, Mutex},
};
use tauri::Manager;

#[derive(Default)]
pub struct LiveStems {
    inner: Arc<Mutex<Inner>>,
}
#[derive(Default)]
struct Inner {
    running: bool,
    generation: u64,
    cancel: Option<PathBuf>,
    status: Value,
    error: String,
}

/// A unit's address as the person typed it: a plain LAN IPv4 address and nothing else reaches the backend.
fn unit(text: &str) -> Result<String, String> {
    let ip: Ipv4Addr = text.trim().parse().map_err(|_| "Enter the XZ's IPv4 address")?;
    if ip.is_unspecified() || ip.is_multicast() || ip.is_broadcast() || ip.is_loopback() {
        return Err("Choose the XZ's LAN address".into());
    }
    Ok(ip.to_string())
}
fn preset(text: &str) -> Result<&str, String> {
    match text {
        "fast" | "balanced" | "umxhq" => Ok(text),
        _ => Err("Unknown separation preset".into()),
    }
}

fn backend(app: &tauri::AppHandle, cancel: &PathBuf) -> Result<std::process::Command, String> {
    let root = crate::resource_root(app)?;
    let mut command = crate::host::backend_command(&root);
    command
        .env("XZ_BUILDER_RESOURCES", &root)
        .env("XZ_BUILDER_CANCEL_FILE", cancel)
        .env("XZ_BUILDER_DATA", app.path().app_local_data_dir().map_err(|e| e.to_string())?)
        .env("XZ_AUDIO_HELPER", root.join(crate::host::executable("xz-audio-helper")))
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(0x08000000);
    }
    Ok(command)
}
fn cancel_path(app: &tauri::AppHandle, name: &str) -> Result<PathBuf, String> {
    let folder = app.path().app_local_data_dir().map_err(|e| e.to_string())?.join("jobs");
    std::fs::create_dir_all(&folder).map_err(|e| e.to_string())?;
    Ok(folder.join(format!("{}-live-stems-{name}.cancel", std::process::id())))
}

#[tauri::command]
pub fn live_stems_start(app: tauri::AppHandle, units: Vec<String>, search: bool, preset_id: String) -> Result<(), String> {
    let units = units.iter().map(|text| unit(text)).collect::<Result<Vec<_>, _>>()?;
    if units.is_empty() && !search {
        return Err("Enter the XZ's address".into());
    }
    if units.len() > 4 {
        return Err("At most four units".into());
    }
    let request = json!({"method":"live_stems_serve","units":units,"search":search,"preset":preset(&preset_id)?});
    let state = app.state::<LiveStems>().inner.clone();
    let generation;
    let cancel;
    {
        let mut inner = state.lock().map_err(|_| "Live stems state unavailable")?;
        if inner.running {
            return Err("Live stems are already on".into());
        }
        inner.generation += 1;
        generation = inner.generation;
        cancel = cancel_path(&app, &generation.to_string())?;
        let _ = std::fs::remove_file(&cancel);
        inner.running = true;
        inner.cancel = Some(cancel.clone());
        inner.status = Value::Null;
        inner.error.clear();
    }
    std::thread::spawn(move || {
        let outcome = (|| -> Result<String, String> {
            let mut child = backend(&app, &cancel)?.spawn().map_err(|e| format!("Builder backend is unavailable: {e}"))?;
            child
                .stdin
                .take()
                .ok_or("Backend input unavailable")?
                .write_all(&serde_json::to_vec(&request).map_err(|e| e.to_string())?)
                .map_err(|e| e.to_string())?;
            let stdout = child.stdout.take().ok_or("Backend output unavailable")?;
            let mut ending = String::new();
            for line in BufReader::new(stdout).lines() {
                let line = line.map_err(|e| e.to_string())?;
                if line.len() > 65536 {
                    continue;
                }
                let Ok(event) = serde_json::from_str::<Value>(&line) else { continue };
                if event["event"] == "progress" && event["stage"] == "live" {
                    if let Ok(mut inner) = state.lock() {
                        if inner.generation == generation {
                            inner.status = event["status"].clone();
                        }
                    }
                } else if event["event"] == "result" && event["cancelled"] != true {
                    ending = event["error"].as_str().unwrap_or("").to_string();
                }
            }
            let _ = child.wait();
            Ok(ending)
        })();
        if let Ok(mut inner) = state.lock() {
            if inner.generation == generation {
                inner.running = false;
                inner.cancel = None;
                inner.status = Value::Null;
                inner.error = match outcome {
                    Ok(text) => text,
                    Err(text) => text,
                };
            }
        }
        let _ = std::fs::remove_file(cancel);
    });
    Ok(())
}

#[tauri::command]
pub fn live_stems_status(app: tauri::AppHandle) -> Result<Value, String> {
    let state = app.state::<LiveStems>();
    let inner = state.inner.lock().map_err(|_| "Live stems state unavailable")?;
    Ok(json!({"running":inner.running,"status":inner.status,"error":inner.error}))
}

pub fn stop(state: &LiveStems) -> Result<(), String> {
    let inner = state.inner.lock().map_err(|_| "Live stems state unavailable")?;
    if let (true, Some(path)) = (inner.running, inner.cancel.as_ref()) {
        std::fs::write(path, b"cancel").map_err(|e| e.to_string())?;
    }
    Ok(())
}
#[tauri::command]
pub fn live_stems_stop(app: tauri::AppHandle) -> Result<(), String> {
    stop(&app.state::<LiveStems>())
}

/// The two short questions of the page: what would run here (`plan`), and emptying the cache (`clear_cache`,
/// refused while the server is on, which holds some of those files open).
#[tauri::command]
pub async fn live_stems_ask(app: tauri::AppHandle, what: String) -> Result<Value, String> {
    let method = match what.as_str() {
        "plan" => "live_stems_plan",
        "clear_cache" => "live_stems_clear_cache",
        _ => return Err("Unknown live stems question".into()),
    };
    if method == "live_stems_clear_cache" && app.state::<LiveStems>().inner.lock().map_err(|_| "Live stems state unavailable")?.running {
        return Err("Turn live stems off before clearing the cache".into());
    }
    tauri::async_runtime::spawn_blocking(move || {
        let cancel = cancel_path(&app, what.as_str())?;
        let mut child = backend(&app, &cancel)?.spawn().map_err(|e| format!("Builder backend is unavailable: {e}"))?;
        child
            .stdin
            .take()
            .ok_or("Backend input unavailable")?
            .write_all(&serde_json::to_vec(&json!({ "method": method })).map_err(|e| e.to_string())?)
            .map_err(|e| e.to_string())?;
        let output = child.wait_with_output().map_err(|e| e.to_string())?;
        for line in String::from_utf8_lossy(&output.stdout).lines().rev() {
            if let Ok(event) = serde_json::from_str::<Value>(line) {
                if event["event"] == "result" {
                    return if event["ok"] == true {
                        Ok(event["result"].clone())
                    } else {
                        Err(event["error"].as_str().unwrap_or("The backend refused").to_string())
                    };
                }
            }
        }
        Err("Builder backend ended without a result".into())
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn only_lan_addresses_and_known_presets_pass() {
        for text in ["127.0.0.1", "0.0.0.0", "224.0.0.1", "255.255.255.255", "example.com", "1.2.3.4;reboot", ""] {
            assert!(unit(text).is_err(), "{text}");
        }
        assert_eq!(unit(" 192.168.12.147 ").unwrap(), "192.168.12.147");
        assert!(preset("fast").is_ok() && preset("balanced").is_ok() && preset("umxhq").is_ok());
        assert!(preset("fast; rm").is_err());
    }
}
