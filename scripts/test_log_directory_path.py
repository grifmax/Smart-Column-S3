"""Source-level regression checks for LittleFS log directory handling.

The ESP32 VFS treats a trailing slash in mkdir/open as a file path and cannot
create the directory. Directory operations must use "/logs"; file names keep
the "/logs/" prefix. Run: python scripts/test_log_directory_path.py
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]


def main():
    config = (ROOT / "src/config.h").read_text(encoding="utf-8")
    match = re.search(r'^#define\s+LOG_DIR_PATH\s+"([^"]*)"', config, re.M)
    assert match, "LOG_DIR_PATH must be defined"
    directory = match.group(1)
    assert directory == "/logs", directory
    assert not directory.endswith("/"), "directory path must not end with slash"
    assert re.search(r'^#define\s+LOG_FILE_PREFIX\s+LOG_DIR_PATH\s+"/"', config, re.M)

    logger = (ROOT / "src/storage/logger.cpp").read_text(encoding="utf-8")
    assert "LittleFS.mkdir(LOG_FILE_PREFIX)" not in logger
    assert "LittleFS.open(LOG_FILE_PREFIX)" not in logger
    assert "LittleFS.exists(LOG_FILE_PREFIX)" not in logger
    assert "LittleFS.exists(LOG_DIR_PATH)" not in logger, "exists() logs E on a missing dir"
    assert "LittleFS.mkdir(LOG_DIR_PATH)" in logger
    assert "LittleFS.open(LOG_DIR_PATH)" in logger
    assert logger.count("ensureLogDirectory()") >= 3, "init/start/helper calls expected"
    assert "Failed to create log directory" in logger

    history = (ROOT / "src/history.cpp").read_text(encoding="utf-8")
    assert "LittleFS.exists(HISTORY_DIR)" not in history
    assert "LittleFS.mkdir(HISTORY_DIR)" in history
    profiles = (ROOT / "src/profiles.cpp").read_text(encoding="utf-8")
    assert "LittleFS.exists(PROFILES_DIR)" not in profiles
    assert "LittleFS.mkdir(PROFILES_DIR)" in profiles

    shared = (ROOT / "src/interface/webserver_shared.cpp").read_text(encoding="utf-8")
    assert "LittleFS.exists(LOG_FILE_PREFIX)" not in shared
    assert "LittleFS.exists(LOG_DIR_PATH)" in shared
    print("PASS: first-boot directory creation contract (9 checks)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
