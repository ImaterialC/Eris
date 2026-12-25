#pragma once

#include <cstdarg>
#include <string>

namespace eris::log {

enum class Level {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3,
};

Level ParseLevel(const std::string& name);
const char* LevelToString(Level level);

void SetLevel(Level level);
Level GetLevel();

// Opens <modDir>/eris.log (rotating previous eris.log to eris.prev.log).
// Safe to call once storage bootstrap resolves the active directory.
// Before InitFile() is called, messages go strictly to Android logcat (or stderr on host).
void InitFile(const std::string& modDir, const std::string& fallbackFile = "");
void CloseFile();
std::string GetLogPath();

void Write(Level level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void WriteV(Level level, const char* fmt, va_list args);

inline void Debug(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
inline void Info(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
inline void Warn(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
inline void Error(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

inline void Debug(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteV(Level::Debug, fmt, args);
    va_end(args);
}

inline void Info(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteV(Level::Info, fmt, args);
    va_end(args);
}

inline void Warn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteV(Level::Warn, fmt, args);
    va_end(args);
}

inline void Error(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteV(Level::Error, fmt, args);
    va_end(args);
}

}  // namespace eris::log
