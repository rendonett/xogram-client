// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

namespace Xogram::Plugins::Workshop {

// For the AI assistant writing plugins: it reads, checks and saves drafts;
// only the user installs and runs one.

[[nodiscard]] QString Reference(); // the plugin API, for the system prompt
[[nodiscard]] QString List(); // installed plugins, a line each
[[nodiscard]] QString Source(const QString &id); // installed or draft
[[nodiscard]] QString Log(const QString &id);
[[nodiscard]] QString Check(const QString &code); // "OK …" or "Error: …"

struct Saved {
	QString id;
	QString name;
	QString error;
};
[[nodiscard]] Saved SaveDraft(const QString &code);
[[nodiscard]] QString DraftPath(const QString &id);
[[nodiscard]] bool HasDraft(const QString &id);

struct Installed {
	bool ok = false;
	QString error;
};
[[nodiscard]] Installed InstallDraft(const QString &id);

} // namespace Xogram::Plugins::Workshop
