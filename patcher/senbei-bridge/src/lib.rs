//! Isolated Senbei bridge for Project Eris (`libsenbei_jni.so` on Android, shared `unpack` module for CLI).
//!
//! Licensed under AGPL-3.0-only (derivative of Tenshou170/Senbei).

pub mod unpack;

#[cfg(target_os = "android")]
mod jni_exports {
    use std::panic::{catch_unwind, AssertUnwindSafe};
    use std::path::Path;

    use jni::objects::{JObject, JString};
    use jni::sys::{jboolean, jstring, JNI_FALSE, JNI_TRUE};
    use jni::JNIEnv;

    use crate::unpack::{failure_json, probe, unpack};

    fn string_arg(env: &mut JNIEnv, value: &JString) -> Option<String> {
        let raw = env.get_string(value).ok()?;
        Some(String::from(raw))
    }

    #[no_mangle]
    pub extern "system" fn Java_dev_imaterial_cornelia_eris_unpack_SenbeiNative_nativeIsProtectedLibrary(
        mut env: JNIEnv,
        _instance: JObject,
        path: JString,
    ) -> jboolean {
        let Some(path) = string_arg(&mut env, &path) else {
            return JNI_FALSE;
        };
        match catch_unwind(AssertUnwindSafe(|| probe(Path::new(&path)))) {
            Ok(true) => JNI_TRUE,
            _ => JNI_FALSE,
        }
    }

    #[no_mangle]
    pub extern "system" fn Java_dev_imaterial_cornelia_eris_unpack_SenbeiNative_nativeUnpackLibrary(
        mut env: JNIEnv,
        _instance: JObject,
        input: JString,
        output: JString,
        work_dir: JString,
    ) -> jstring {
        let json = match (
            string_arg(&mut env, &input),
            string_arg(&mut env, &output),
            string_arg(&mut env, &work_dir),
        ) {
            (Some(i), Some(o), Some(w)) => {
                match catch_unwind(AssertUnwindSafe(|| {
                    unpack(Path::new(&i), Path::new(&o), Path::new(&w))
                })) {
                    Ok(Ok(facts)) => serde_json::to_string(&facts)
                        .unwrap_or_else(|e| failure_json(&format!("report encoding failed: {e}"))),
                    Ok(Err(error)) => failure_json(&error),
                    Err(_) => failure_json("unpack aborted by an internal panic"),
                }
            }
            _ => failure_json("arguments could not be read"),
        };

        match env.new_string(json) {
            Ok(value) => value.into_raw(),
            Err(_) => std::ptr::null_mut(),
        }
    }
}
