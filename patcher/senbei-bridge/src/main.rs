use std::env;
use std::path::PathBuf;
use std::process::ExitCode;

use senbei_jni::unpack::{failure_json, probe, unpack};
use serde::Serialize;

#[derive(Serialize)]
struct ProbeResponse {
    ok: bool,
    protected: bool,
}

fn print_usage() {
    eprintln!(
        "Usage:\n  eris-senbei-cli is-protected <input.so>\n  eris-senbei-cli unpack <input.so> <output.so> --work-dir <dir>"
    );
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    if args.is_empty() {
        print_usage();
        return ExitCode::from(2);
    }

    match args[0].as_str() {
        "is-protected" => {
            if args.len() != 2 {
                print_usage();
                return ExitCode::from(2);
            }
            let input = PathBuf::from(&args[1]);
            let protected = probe(&input);
            println!(
                "{}",
                serde_json::to_string(&ProbeResponse { ok: true, protected })
                    .unwrap_or_else(|_| "{\"ok\":true,\"protected\":false}".to_owned())
            );
            ExitCode::SUCCESS
        }
        "unpack" => {
            if args.len() < 3 {
                print_usage();
                return ExitCode::from(2);
            }
            let input = PathBuf::from(&args[1]);
            let output = PathBuf::from(&args[2]);
            let mut work_dir: Option<PathBuf> = None;

            let mut idx = 3;
            while idx < args.len() {
                if args[idx] == "--work-dir" && idx + 1 < args.len() {
                    work_dir = Some(PathBuf::from(&args[idx + 1]));
                    idx += 2;
                } else {
                    eprintln!("Unknown argument: {}", args[idx]);
                    print_usage();
                    return ExitCode::from(2);
                }
            }

            let work = work_dir.unwrap_or_else(|| env::temp_dir().join("eris-senbei-work"));
            match unpack(&input, &output, &work) {
                Ok(facts) => {
                    println!(
                        "{}",
                        serde_json::to_string(&facts)
                            .unwrap_or_else(|e| failure_json(&format!("encode failed: {e}")))
                    );
                    ExitCode::SUCCESS
                }
                Err(err) => {
                    println!("{}", failure_json(&err));
                    ExitCode::from(1)
                }
            }
        }
        _ => {
            print_usage();
            ExitCode::from(2)
        }
    }
}
