// Central list of QSettings keys so that MainWindow, PreferencesDialog and modules agree on them.
#pragma once

namespace mats::gui::keys {

// UI state
inline constexpr const char* kGeometry = "ui/geometry";
inline constexpr const char* kWindowState = "ui/windowState";
inline constexpr const char* kTheme = "ui/theme";
inline constexpr const char* kCurrentModule = "ui/currentModule";
inline constexpr const char* kModuleStatePrefix = "modules/";  // + <moduleId>/state (JSON text)
inline constexpr const char* kRecentFiles = "recent/files";
inline constexpr const char* kRecentUrls = "recent/urls";

// General
inline constexpr const char* kLanguage = "general/language";
inline constexpr const char* kRecentCount = "general/recentCount";
inline constexpr const char* kRestoreSession = "general/restoreSession";

// Analysis (ETR 290 thresholds). Stored under analysis/etr290/<code> as number (unit in the table).
inline constexpr const char* kEtr290Prefix = "analysis/etr290/";

// Network
inline constexpr const char* kNetBufferKb = "network/bufferKb";
inline constexpr const char* kNetInterface = "network/interface";
inline constexpr const char* kNetSrtLatency = "network/srtLatencyMs";

// Monitoring
inline constexpr const char* kSnmpTargets = "monitoring/snmpTargets";  // JSON array [{host,port,community}]
inline constexpr const char* kStatusHttpPort = "monitoring/statusHttpPort";
inline constexpr const char* kReportDir = "monitoring/reportDir";

// Paths
inline constexpr const char* kFfmpegPath = "paths/ffmpeg";
inline constexpr const char* kVmafModelPath = "paths/vmafModel";
inline constexpr const char* kProfilesDir = "paths/profilesDir";

}  // namespace mats::gui::keys
