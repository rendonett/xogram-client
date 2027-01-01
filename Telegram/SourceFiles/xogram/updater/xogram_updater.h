// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QString>
#include <memory>

namespace Ui {
class Show;
} // namespace Ui

namespace Xogram::Updater {

enum class InstallKind {
	WindowsPortable,
	LinuxAppImage,
	LinuxLocalInstall,
	LinuxSystemPackage,
	ManualDownload,
};

enum class State {
	Idle,
	Checking,
	UpToDate,
	Available,
	Downloading,
	Verifying,
	Preparing,
	ReadyToRestart,
	Error,
};

struct ReleaseInfo {
	QString tag;
	QString version;
	QString title;
	QString notes;
	QString htmlUrl;
	QString publishedAt;
	bool preRelease = false;
	QString assetName;
	QString assetUrl;
	qint64 assetSize = 0;
	QString sumsUrl;
	QString aurPkgUrl;
};

struct BackupInfo {
	bool exists = false;
	QString version;
	QString replacedBy;
	QString createdAt;
	QString backupDir;
	QString rollbackScript;
	qint64 sizeBytes = 0;
};

struct Snapshot {
	State state = State::Idle;
	InstallKind kind = InstallKind::ManualDownload;
	QString currentVersion;
	ReleaseInfo release;
	qint64 downloadedBytes = 0;
	qint64 totalBytes = 0;
	QString statusMessage;
	QString errorMessage;
	bool autoCheck = true;
	bool includePreRelease = false;
	QString skippedVersion;
	qint64 lastCheckEpoch = 0;
	BackupInfo backup;

	[[nodiscard]] bool shouldShowBanner() const;
	[[nodiscard]] QString bannerText() const;
	[[nodiscard]] bool supportsInAppUpdate() const;
};

void Start();
void Shutdown();

[[nodiscard]] Snapshot Current();
[[nodiscard]] rpl::producer<> Changes();

[[nodiscard]] QString CurrentVersion();
[[nodiscard]] int CompareVersions(const QString &a, const QString &b);
[[nodiscard]] QString InstallKindLabel(InstallKind kind);

void CheckNow(bool userInitiated = false);
void StartDownloadAndInstall();
void CancelDownload();
void SkipCurrentUpdate();
void ClearSkippedVersion();
void SetAutoCheck(bool enabled);
void SetIncludePreRelease(bool enabled);

[[nodiscard]] BackupInfo InspectBackup();
bool TriggerRollback(QString *errorOut = nullptr);
bool RemoveBackup(QString *errorOut = nullptr);

void ShowBox(std::shared_ptr<Ui::Show> show);

} // namespace Xogram::Updater
