// SPDX-License-Identifier: GPL-3.0-or-later
//! The command line modes, dispatched before the launcher window is created.

use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;

use crate::cli_progress::{self, Output};
use crate::config::{self, Config};
use crate::{dump, lan, nsp, paths, play_run, profiles, relay, saveimport, settings, setup_run, shaders, themes, unpack};

/// `--host [options]`: the relay alone, no window, log lines on stdout, until Ctrl+C. Listens on 0.0.0.0:47610 by default. The options are
/// the relay crate's (pokopia_relay::cli, shared with the standalone `pokopia-relay` server); `--no-udp`: no relay UDP (game datagrams stay
/// on the TCP links, as with the parent project's relay).
pub fn run_headless(args: &[String]) -> i32 {
    attach_console();
    #[cfg(windows)]
    hook_cancel();
    let mut a = match relay::cli::parse(args) {
        Ok(a) => a,
        Err(e) => {
            eprintln!("{}", e);
            eprintln!("Usage: Recompia --host {}", relay::cli::OPTIONS);
            return 2;
        }
    };
    let quiet = a.quiet;
    let log: Arc<dyn Fn(&str) + Send + Sync> = Arc::new(move |line: &str| {
        if !quiet {
            println!("{}", line)
        }
    });
    a.cfg.log = Some(log);
    let mut srv = match relay::RelayServer::start(a.addr, a.cfg, a.stats_s) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("cannot listen on {}: {}", a.addr, e);
            return 1;
        }
    };
    let [running, open] = relay::cli::banner(srv.local_addr());
    println!("{} Ctrl+C stops it.", running);
    println!("{}", open);
    for line in lan::log_lines(&lan::report(), srv.local_addr().port()) {
        println!("{}", line);
    }
    while !CANCEL.load(Ordering::SeqCst) {
        std::thread::sleep(std::time::Duration::from_millis(200));
    }
    srv.stop();
    0
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Mode {
    Setup,
    Play,
}

impl Mode {
    fn options(self) -> &'static str {
        match self {
            Self::Setup => "--set-up [--game <dir>] [--dump=<.nup/.nx file or dump folder>] [--dlc=<.nsp file>]",
            Self::Play => "--play [--game <dir>] [--profile <name>]",
        }
    }
}

#[derive(Debug, Default, PartialEq, Eq)]
struct InstallArgs {
    game: Option<PathBuf>,
    dump: Option<PathBuf>,
    dlc: Option<PathBuf>,
    /// `--play` only: the profile to play, by name in any case or by id (profiles::find)
    profile: Option<String>,
}

fn parse_install<'a>(mode: Mode, args: impl IntoIterator<Item = &'a str>) -> Result<InstallArgs, String> {
    let mut options = InstallArgs::default();
    let mut args = args.into_iter();
    while let Some(arg) = args.next() {
        let profile = match arg {
            "--profile" => Some(args.next().filter(|s| !s.starts_with("--")).ok_or("--profile needs a name.")?),
            _ => arg.strip_prefix("--profile="),
        };
        if let Some(name) = profile {
            if mode != Mode::Play {
                return Err(format!("Unknown option: {arg}"));
            }
            if options.profile.is_some() {
                return Err("Use --profile only once.".into());
            }
            if name.trim().is_empty() {
                return Err("--profile needs a name.".into());
            }
            options.profile = Some(name.to_string());
            continue;
        }
        let (slot, path) = match arg {
            "--game" => (&mut options.game, args.next().filter(|s| !s.starts_with("--")).ok_or("--game needs a folder.")?),
            _ => match arg.split_once('=') {
                Some(("--dump", path)) if mode == Mode::Setup => (&mut options.dump, path),
                Some(("--dlc", path)) if mode == Mode::Setup => (&mut options.dlc, path),
                _ => return Err(format!("Unknown option: {arg}")),
            },
        };
        if slot.is_some() {
            return Err(format!("Use {} only once.", arg.split('=').next().unwrap_or(arg)));
        }
        if path.is_empty() {
            return Err(format!("{} needs a file or folder.", arg.split('=').next().unwrap_or(arg)));
        }
        *slot = Some(PathBuf::from(path));
    }
    Ok(options)
}

/// Where every option is described in full (Settings > About links it too). A test keeps it naming every option `--help` lists.
pub const DOCS_PAGE: &str = "docs/command-line.md";

/// `--help`: the modes and their options, the relay's options, and the page with the rest.
fn help() -> String {
    format!(
        "Without options the launcher opens its window, which checks for updates.\n\n\
         Usage:\n  Recompia {}\n  Recompia {}\n  Recompia --host {}\n  Recompia --help\n\n\
         --play starts singleplayer without the window and returns the game's exit code. --profile plays that profile's save\n\
         (the name in any case). --set-up builds the game without the window. --host runs the Link Play relay until Ctrl+C.\n\
         None of them checks for launcher updates. Exit code 2: a wrong option.\n\n\
         Every option, with examples: {} in the source code (launcher: Settings > About > Command line options).",
        Mode::Play.options(),
        Mode::Setup.options(),
        relay::cli::OPTIONS,
        DOCS_PAGE
    )
}

/// The command line mode `args` ask for, run to its end: Some(exit code), or None for the window. `--set-up` and `--play` take
/// no update of the launcher: an install RecompLauncher keeps takes none of its own (managed.rs), and a shortcut that should check
/// opens the window (Steam's do, steam.rs).
pub fn dispatch(args: &[String]) -> Option<i32> {
    let (index, arg) = args.iter().enumerate().find(|(_, arg)| matches!(arg.as_str(), "--host" | "--set-up" | "--play" | "--help" | "-h"))?;
    let mode = match arg.as_str() {
        "--host" => return Some(run_headless(args)),
        "--help" | "-h" => {
            attach_console();
            println!("{}", help());
            return Some(0);
        }
        "--set-up" => Mode::Setup,
        _ => Mode::Play,
    };
    attach_console();
    let options = args[..index].iter().chain(&args[index + 1..]).map(String::as_str);
    let options = match parse_install(mode, options) {
        Ok(options) => options,
        Err(e) => {
            eprintln!("{e}");
            eprintln!("Usage: Recompia {}", mode.options());
            return Some(2);
        }
    };
    Some(match mode {
        Mode::Setup => {
            hook_cancel();
            match Output::with_heartbeat(|out| set_up(options, out)) {
                Ok(message) => {
                    cli_progress::print(100, &message);
                    0
                }
                Err(message) => {
                    println!("Setup failed: {}", cli_progress::one_line(&message));
                    1
                }
            }
        }
        Mode::Play => match play(options) {
            Ok(code) => code,
            Err(e) => {
                eprintln!("{e}");
                1
            }
        },
    })
}

fn absolute(path: &Path) -> Result<PathBuf, String> {
    std::path::absolute(path).map_err(|e| format!("Cannot resolve {}: {e}", path.display()))
}

fn install(game: Option<PathBuf>) -> Result<(PathBuf, Config), String> {
    let cfg = config::load_config_from_disk()?;
    let dir = game.unwrap_or_else(|| paths::game_dir_of(&cfg));
    Ok((absolute(&dir)?, cfg))
}

/// `--set-up`: the window's "choose game files" (unpacking a package into `<game>/nup_dump`, saving the choice) when `--dump=`
/// names one, the add-on when `--dlc=` does, then Set up. Without `--dump=` the saved choice is used: RecompLauncher runs it so
/// after the player has deleted the package (`keeps_copy` in recomplauncher.json), and the unpacked copy is still there.
fn set_up(options: InstallArgs, out: &Output) -> Result<String, String> {
    let (dir, mut cfg) = install(options.game)?;
    let cancelled = || CANCEL.load(Ordering::SeqCst);
    if let Some(path) = options.dump {
        let path = absolute(&path)?;
        let dump_dir = if path.is_dir() {
            path
        } else if path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("nup") || ext.eq_ignore_ascii_case("nx")) {
            out.report("import", 0, 0, "Unpacking your game files...");
            unpack::import_package(&dir, &path, &mut |done, total, _| {
                out.report("import", done, total, "Unpacking your game files...");
            }, &cancelled)?
        } else {
            return Err(format!("Choose a .nup or .nx game package or a dump folder. {} is not one of these.", path.display()));
        };
        if cancelled() {
            return Err(unpack::CANCELLED.into());
        }
        out.report("import", 1, 1, "Checking your game files...");
        dump::save_choice(&dir, &mut cfg, &dump::fwd(&dump_dir))?;
    }
    if cfg.dump_dir.trim().is_empty() {
        return Err("Choose your game files in the launcher or pass their path with --dump=.".into());
    }
    if let Some(path) = options.dlc {
        let path = absolute(&path)?;
        if !path.is_file() {
            return Err(format!("Choose the decrypted add-on (DLC) .nsp file. {} is not a file.", path.display()));
        }
        out.report("dlc", 0, 0, "Unpacking the add-on (DLC)...");
        let ids = nsp::import_dlc(&dir, &path, &cancelled)?;
        out.report("dlc", 1, 1, &format!("Add-on (DLC) added: {}.", ids.join(", ")));
    }
    let end = setup_run::run(&dir, &cfg, cfg.gentle_build, &CANCEL, &mut |p| {
        out.report(&p.phase, p.done, p.total, &p.message);
    });
    match end.state {
        shaders::RunState::Done => Ok(end.message),
        _ => Err(end.message),
    }
}

/// `--play`: what the window's Play does for a singleplayer start with mods, waiting for the game. Ok: the game's exit code.
fn play(options: InstallArgs) -> Result<i32, String> {
    let (dir, cfg) = install(options.game)?;
    // before prepare: it writes the active profile's ids into pkp.ini (play_run apply_active). Stays active afterwards, as a pick on
    // the Profiles page does (pkp.ini holds one account).
    if let Some(name) = &options.profile {
        // the Profiles page's refusal (profile_cmds profiles_guard): a running game holds the save of the profile pkp.ini names
        if saveimport::game_running() {
            return Err("The game is running. Close it first, then change profiles.".into());
        }
        let p = profiles::select_named(&dir, name)?;
        println!("Profile: {}", p.name);
    }
    // the game icon follows the player's theme (branding.rs), whose pictures live in the themes folder
    themes::init_default();
    play_run::prepare(&dir, &cfg, |notice| println!("{notice}"))?;
    play_run::prepare_singleplayer(&dir)?;
    // as at every window start (main.rs, #239): nothing left from an earlier Link Play session decides this one
    if let Err(e) = settings::reset_link_play(&dir) {
        eprintln!("Link Play reset: {e}");
    }
    let run = play_run::Run::new(&dir, &cfg, false)?;
    println!("{}", run.initial_status().message);
    let end = run.run(None, |status| println!("{}", status.message), |_| (Vec::new(), String::new()), || || {})?;
    println!("{}", end.message);
    Ok(end.code.unwrap_or(1))
}

static CANCEL: AtomicBool = AtomicBool::new(false);

fn attach_console() {
    #[cfg(windows)]
    win_console::attach();
}

fn hook_cancel() {
    #[cfg(windows)]
    win_console::hook_cancel();

    #[cfg(unix)]
    {
        extern "C" fn cancel(_: libc::c_int) {
            CANCEL.store(true, Ordering::SeqCst);
        }
        // The handler only touches a lock-free atomic. Setup's tools see the flag through their own cancellation paths.
        unsafe {
            let mut action: libc::sigaction = std::mem::zeroed();
            action.sa_sigaction = cancel as *const () as libc::sighandler_t;
            action.sa_flags = libc::SA_RESTART;
            libc::sigemptyset(&mut action.sa_mask);
            libc::sigaction(libc::SIGINT, &action, std::ptr::null_mut());
            libc::sigaction(libc::SIGTERM, &action, std::ptr::null_mut());
        }
    }
}

#[cfg(windows)]
mod win_console {
    use super::{CANCEL, Ordering};

    extern "system" {
        fn AttachConsole(pid: u32) -> i32;
        fn SetConsoleCtrlHandler(handler: Option<unsafe extern "system" fn(u32) -> i32>, add: i32) -> i32;
    }

    /// The GUI-subsystem exe attaches to the launching terminal. A missing parent console is harmless.
    pub fn attach() {
        const ATTACH_PARENT_PROCESS: u32 = u32::MAX;
        unsafe { AttachConsole(ATTACH_PARENT_PROCESS); }
    }

    pub fn hook_cancel() {
        unsafe extern "system" fn on_ctrl(_kind: u32) -> i32 {
            CANCEL.store(true, Ordering::SeqCst);
            1
        }
        unsafe { SetConsoleCtrlHandler(Some(on_ctrl), 1); }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(mode: Mode, args: &[&str]) -> Result<InstallArgs, String> {
        parse_install(mode, args.iter().copied())
    }

    #[test]
    fn setup_accepts_the_game_folder_and_both_import_options() {
        let options = parse(Mode::Setup, &["--dlc=downloaded add-ons", "--game", "my game", "--dump=game=update.nx"]).unwrap();
        assert_eq!(options.game, Some(PathBuf::from("my game")));
        assert_eq!(options.dump, Some(PathBuf::from("game=update.nx")));
        assert_eq!(options.dlc, Some(PathBuf::from("downloaded add-ons")));
        assert_eq!(parse(Mode::Setup, &[]).unwrap(), InstallArgs::default());
        assert_eq!(parse(Mode::Play, &[]).unwrap(), InstallArgs::default());
        assert_eq!(parse(Mode::Play, &["--game", "my game"]).unwrap().game, options.game);
    }

    #[test]
    fn the_docs_page_names_every_option_help_lists() {
        let page = include_str!("../../../docs/command-line.md");
        let help = help();
        let options: Vec<&str> = help
            .split(|c: char| !(c.is_ascii_alphanumeric() || c == '-'))
            .filter(|w| w.starts_with("--") && w.len() > 2)
            .collect();
        assert!(options.len() > 25, "{options:?}");
        for option in options {
            assert!(page.contains(&format!("`{option}")), "{DOCS_PAGE} has no row for {option}");
        }
        assert!(help.contains(DOCS_PAGE));
    }

    #[test]
    fn help_is_a_mode_of_its_own() {
        assert_eq!(dispatch(&["--help".to_string()]), Some(0));
        assert_eq!(dispatch(&["-h".to_string()]), Some(0));
        assert_eq!(dispatch(&[]), None);
    }

    #[test]
    fn play_takes_a_profile_name_as_typed() {
        assert_eq!(parse(Mode::Play, &["--profile", "jake"]).unwrap().profile.as_deref(), Some("jake"));
        assert_eq!(parse(Mode::Play, &["--profile=Mary Jane", "--game", "g"]).unwrap().profile.as_deref(), Some("Mary Jane"));
        for args in [&["--profile"][..], &["--profile", "--game", "g"], &["--profile="], &["--profile", " "], &["--profile", "a", "--profile=b"]] {
            assert!(parse(Mode::Play, args).is_err(), "{args:?}");
        }
        assert!(parse(Mode::Setup, &["--profile", "jake"]).is_err());
    }

    #[test]
    fn invalid_or_duplicate_arguments_are_refused() {
        for args in [
            &["--game"][..], &["--game", ""], &["--game", "--dlc=x"], &["--dump="], &["--dlc="],
            &["--dump", "x"], &["--unknown"], &["--game", "x", "--game", "y"], &["--dump=x", "--dump=y"], &["--play"],
        ] {
            assert!(parse(Mode::Setup, args).is_err(), "{args:?}");
        }
        assert!(parse(Mode::Play, &["--dump=x"]).is_err());
        assert!(parse(Mode::Play, &["--dlc=x"]).is_err());
    }
}
