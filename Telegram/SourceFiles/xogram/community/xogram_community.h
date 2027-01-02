// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include <QtCore/QRect>
#include <QtCore/QString>

#include <optional>
#include <vector>

class QPainter;
class PeerData;

namespace Ui {
class Show;
} // namespace Ui

namespace Xogram::Community {

struct PeerInfo {
	int64 bareId = 0;
	QString role;   // "founder", "dev", "friend", "xogram"
	QString label;  // Human-readable title shown on badge click
	QString source; // "self", "registry", "p2p", "manual"
	int giftsCount = 0;
	qint64 updatedAt = 0;

	[[nodiscard]] bool isFounder() const {
		return (role == u"founder"_q) || (role == u"dev"_q);
	}
};

struct Options {
	bool showSelfBadge = true;
	QString selfRole = u"xogram"_q;
	QString selfLabel = u"Участник xogram"_q;
	QString registryUrl = u"https://raw.githubusercontent.com/rendonett/xogram/main/community/badges.json"_q;
	bool autoFetchRegistry = true;
};

void Start();

[[nodiscard]] const Options &CurrentOptions();
void ApplyOptions(Options options);

[[nodiscard]] std::optional<PeerInfo> LookupPeer(not_null<PeerData*> peer);
[[nodiscard]] std::optional<PeerInfo> LookupBareId(int64 bareId);
[[nodiscard]] bool IsXogramPeer(not_null<PeerData*> peer);

void RegisterPeer(
	int64 bareId,
	const QString &role,
	const QString &label,
	const QString &source,
	int giftsCount = 0);
void RemovePeer(int64 bareId);

[[nodiscard]] std::vector<PeerInfo> AllKnownPeers();
[[nodiscard]] int KnownPeersCount();

void RefreshRegistryNow(Fn<void(bool ok, int count, QString error)> done = nullptr);
[[nodiscard]] rpl::producer<> Changes();

void PaintXogramBadge(QPainter &p, const QRect &rect, bool isFounder);

void ShowCommunityBox(std::shared_ptr<Ui::Show> show);

} // namespace Xogram::Community
