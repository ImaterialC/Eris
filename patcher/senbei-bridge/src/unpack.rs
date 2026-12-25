use std::path::Path;
use std::sync::Once;
use std::time::Instant;

use memmap2::MmapOptions;
use senbei_engine::android::{
    extract_stage2, is_protected_libil2cpp, restore_libil2cpp, ExtractOptions, RestoreOptions,
};
use serde::Serialize;

const STAGE2_SUBDIR: &str = "stage2";
const TEMP_SUBDIR: &str = "tmp";

const ELFCLASS64: u8 = 2;
const EM_AARCH64: u16 = 0xb7;

static TEMP_ROOT: Once = Once::new();

#[derive(Debug, Serialize)]
pub struct UnpackFacts {
    pub ok: bool,
    pub output_bytes: u64,
    pub elapsed_ms: u64,
    pub sections: usize,
    pub segments: usize,
    pub dynamic_symbols: usize,
    pub dynamic_relocations: usize,
    pub private_payload_section: bool,
}

#[derive(Debug, Serialize)]
pub struct Failure {
    pub ok: bool,
    pub error: String,
}

pub fn failure_json(error: &str) -> String {
    serde_json::to_string(&Failure {
        ok: false,
        error: error.to_owned(),
    })
    .unwrap_or_else(|_| "{\"ok\":false,\"error\":\"unreportable failure\"}".to_owned())
}

pub fn looks_like_aarch64(data: &[u8]) -> bool {
    data.len() > 20
        && data[0..4] == *b"\x7fELF"
        && data[4] == ELFCLASS64
        && u16::from_le_bytes([data[18], data[19]]) == EM_AARCH64
}

pub fn probe(path: &Path) -> bool {
    let Ok(file) = std::fs::File::open(path) else {
        return false;
    };
    // SAFETY: read-only mapping; file handle outlives the mapping.
    let Ok(bytes) = (unsafe { MmapOptions::new().map(&file) }) else {
        return false;
    };
    looks_like_aarch64(&bytes) && is_protected_libil2cpp(&bytes)
}

fn set_temp_root(work_dir: &Path) {
    TEMP_ROOT.call_once(|| {
        let dir = work_dir.join(TEMP_SUBDIR);
        if std::fs::create_dir_all(&dir).is_ok() {
            std::env::set_var("TMPDIR", &dir);
            std::env::set_var("TMP", &dir);
            std::env::set_var("TEMP", &dir);
        }
    });
}

pub fn unpack(input: &Path, output: &Path, work_dir: &Path) -> Result<UnpackFacts, String> {
    if !input.is_file() {
        return Err(format!("input is not a file: {}", input.display()));
    }
    if let Some(parent) = output.parent() {
        std::fs::create_dir_all(parent)
            .map_err(|error| format!("create output directory: {error}"))?;
    }
    std::fs::create_dir_all(work_dir)
        .map_err(|error| format!("create scratch root: {error}"))?;
    set_temp_root(work_dir);

    let stage2 = work_dir.join(STAGE2_SUBDIR);
    let _ = std::fs::remove_dir_all(&stage2);
    std::fs::create_dir_all(&stage2)
        .map_err(|error| format!("create stage-2 workspace: {error}"))?;

    let started = Instant::now();
    let extraction = extract_stage2(&ExtractOptions::with_defaults(
        input.to_path_buf(),
        stage2.clone(),
    ))
    .map_err(|error| format!("stage-2 extraction failed: {error}"))?;

    if !extraction.errors.is_empty() {
        let _ = std::fs::remove_dir_all(&stage2);
        return Err(format!(
            "stage-2 extraction reported {} error(s): {}",
            extraction.errors.len(),
            extraction.errors.join("; ")
        ));
    }

    let report = restore_libil2cpp(&RestoreOptions {
        input: input.to_path_buf(),
        output: output.to_path_buf(),
        index: stage2.join("index.json"),
        dump_auxiliary: None,
        outer_only: false,
        preserve_entrypoint: false,
        verbose: false,
    })
    .map_err(|error| format!("library unpack failed: {error}"))?;

    let _ = std::fs::remove_dir_all(&stage2);

    Ok(UnpackFacts {
        ok: true,
        output_bytes: report.output_size,
        elapsed_ms: started.elapsed().as_millis().min(u64::MAX as u128) as u64,
        sections: report.validation.sections,
        segments: report.validation.segments,
        dynamic_symbols: report.validation.dynamic_symbols,
        dynamic_relocations: report.validation.dynamic_relocations,
        private_payload_section: report.validation.has_louser,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn temp_root(name: &str) -> PathBuf {
        let root = std::env::temp_dir().join(format!("eris-senbei-bridge-{name}"));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).expect("create test root");
        root
    }

    #[test]
    fn recognises_aarch64_elf_header() {
        let mut header = vec![0_u8; 64];
        header[0..4].copy_from_slice(b"\x7fELF");
        header[4] = ELFCLASS64;
        header[18] = 0xb7;
        header[19] = 0x00;
        assert!(looks_like_aarch64(&header));

        header[18] = 0x28; // EM_ARM
        assert!(!looks_like_aarch64(&header));

        header[18] = 0xb7;
        assert!(!looks_like_aarch64(&header[..12]));
    }

    #[test]
    fn missing_input_reports_failure() {
        let root = temp_root("missing");
        let err = unpack(
            &root.join("absent.so"),
            &root.join("out.so"),
            &root.join("work"),
        )
        .expect_err("missing input must fail");
        assert!(err.contains("not a file"), "unexpected error: {err}");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn probe_missing_file_returns_false() {
        let root = temp_root("probe-missing");
        assert!(!probe(&root.join("nope.so")));
        let _ = std::fs::remove_dir_all(&root);
    }
}
