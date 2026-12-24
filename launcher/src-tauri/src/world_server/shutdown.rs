// SPDX-License-Identifier: GPL-3.0-or-later
//! Keep the launcher responsible for the server until the process and listener exit.

use super::{
    build_status, scan_log_for_ready, Inner, ServerStatus, WorldServerState, DEFAULT_TAIL_LINES,
};
use std::io::Write;
use std::sync::mpsc;
use std::thread;
use std::time::{Duration, Instant};

// Must exceed the server's kStopSaveSeconds (60 s, pkp_world_server.h) to give the server time to finish its save.
const STOP_TIMEOUT: Duration = Duration::from_secs(65);

// A compatibility launcher can exit before the actual server. Only probe after
// exit and confirmed startup, so a failed launch on an occupied port can clear.
fn port_released(port: u16) -> std::io::Result<()> {
    std::net::UdpSocket::bind((std::net::Ipv4Addr::UNSPECIFIED, port)).map(drop)
}

fn listener_started(path: &std::path::Path, port: u16) -> bool {
    use std::io::{BufRead, BufReader};
    let Ok(file) = std::fs::File::open(path) else {
        return false;
    };
    let marker = format!("wlink: listening on UDP port {port} ");
    BufReader::new(file)
        .lines()
        .take(512)
        .map_while(Result::ok)
        .any(|line| line.contains(&marker))
}

pub(super) fn refresh_locked(inner: &mut Inner) {
    if let Some(srv) = inner.running.as_mut() {
        if let Ok(Some(exit)) = srv.child.try_wait() {
            if !srv.ready {
                srv.ready = scan_log_for_ready(&srv.log_path, &mut srv.log_scan_pos);
            }
            // The transport starts before the stage loads. Never infer ownership
            // from a busy port alone when startup failed to bind.
            if port_released(srv.port).is_err()
                && (srv.ready || listener_started(&srv.log_path, srv.port))
            {
                return;
            }
            inner.last_exit_code = exit.code();
            inner.running = None;
        }
    }
}

pub fn stop_server(state: &WorldServerState) -> Result<ServerStatus, String> {
    // Pollers and competing starts must see this instance until shutdown completes.
    let deadline = Instant::now() + STOP_TIMEOUT;
    let (pid, pipe) = {
        let mut inner = state.0.lock().unwrap();
        refresh_locked(&mut inner);
        let Some(srv) = inner.running.as_mut() else {
            return Ok(build_status(&mut inner, DEFAULT_TAIL_LINES));
        };
        if srv.stopping {
            return Err("Server shutdown is already in progress.".into());
        }
        let pipe = if srv
            .child
            .try_wait()
            .map_err(|e| format!("Cannot check server exit: {e}"))?
            .is_none()
        {
            srv.stdin.take()
        } else {
            None
        };
        srv.stopping = true;
        (srv.child.id(), pipe)
    };
    // A blocked console must not freeze status polling or defeat the stop deadline.
    // Close stdin after flushing so compatibility layers also receive EOF.
    let (tx, rx) = mpsc::channel();
    if let Some(mut stdin) = pipe {
        thread::spawn(move || {
            if let Err(err) = writeln!(stdin, "stop").and_then(|_| stdin.flush()) {
                let _ = tx.send(err);
            }
        });
    }
    loop {
        {
            let mut inner = state.0.lock().unwrap();
            refresh_locked(&mut inner);
            let Some(srv) = inner.running.as_mut() else {
                return Ok(build_status(&mut inner, DEFAULT_TAIL_LINES));
            };
            if srv.child.id() != pid || !srv.stopping {
                return Err("The active server changed during shutdown.".into());
            }
            if let Ok(err) = rx.try_recv() {
                srv.stopping = false;
                return Err(format!("Could not send stop to the world server: {err}"));
            }
            if Instant::now() >= deadline {
                // Killing the wrapper can orphan a live server or interrupt its world save.
                srv.stopping = false;
                let reason = match srv.child.try_wait() {
                    Ok(Some(_)) => format!(
                        "the launcher process exited but UDP port {} is still unavailable",
                        srv.port
                    ),
                    Ok(None) => format!("process {pid} is still running"),
                    Err(e) => format!("could not check process {pid}: {e}"),
                };
                return Err(format!(
                    "Server shutdown timed out after {} seconds. Check the server log, {reason}.",
                    STOP_TIMEOUT.as_secs()
                ));
            }
        }
        thread::sleep(Duration::from_millis(150));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn startup_requires_evidence_for_the_exact_port() {
        let path = std::env::temp_dir().join(format!("world-listen-{}.log", std::process::id()));
        std::fs::write(
            &path,
            "cannot bind UDP port 4763\n[0.1 I] wlink: listening on UDP port 47630 (max 6 connections)\n",
        )
        .unwrap();
        assert!(listener_started(&path, 47630));
        assert!(!listener_started(&path, 4763));
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn shutdown_requires_a_free_udp_port() {
        let listener = std::net::UdpSocket::bind("0.0.0.0:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        assert!(port_released(port).is_err());
        drop(listener);
        port_released(port).unwrap();
    }
}
