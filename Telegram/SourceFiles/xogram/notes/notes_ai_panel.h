// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ui/rp_widget.h"

class QTextBrowser;

namespace Ui {
class BoxContent;
class GenericBox;
} // namespace Ui

namespace Xogram::Notes {

namespace Ai {
class Engine;
} // namespace Ai

struct AiColors {
	QColor bg;
	QColor fg;
	QColor sub;
	QColor accent;
	QColor link;
	QColor line;
	QColor codeBg;
	QColor rowOver;
	QColor selection;
};

// What the assistant can do with the open note; files are handled
// by the panel itself.
struct AiContext {
	Fn<QString()> currentPath; // relative, empty if none
	Fn<QString()> currentText;
	Fn<QString()> selection;
	Fn<void(QString)> replaceSelection; // inserts at the cursor if none
	Fn<void(QString)> insertAtCursor;
	Fn<void(QString)> insertAtStart;
	Fn<void(QString)> appendToCurrent;
	Fn<void(QString)> replaceNote;
	Fn<void(QString rel)> open;
	Fn<void()> filesChanged;
	Fn<void(object_ptr<Ui::BoxContent>)> showBox;
	Fn<void(QString)> toast;
};

class AiPanel final : public Ui::RpWidget {
public:
	AiPanel(QWidget *parent, AiContext context);
	~AiPanel();

	void setColors(const AiColors &colors);
	void focusInput();
	void showPlugins(bool plugins) {
		setPluginMode(plugins);
	}

	[[nodiscard]] rpl::producer<> closeRequests() const;

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	class Input;
	class Chip;
	class IconButton;

	[[nodiscard]] Ai::Engine &engine() const;
	void setPluginMode(bool plugins);
	void installDraft(const QString &id);
	void showDraftCode(const QString &id);
	[[nodiscard]] QString runPluginTool(
		const QString &name,
		const QJsonObject &arguments);
	void send(const QString &text);
	void sendAction(const QString &prompt);
	void render();
	void renderDelayed();
	void updateGeometries();
	void updateBusy();
	void linkClicked(const QUrl &url);
	[[nodiscard]] QString runTool(
		const QString &name,
		const QJsonObject &arguments);
	[[nodiscard]] QString contextLine() const;

	const AiContext _context;
	AiColors _colors;
	std::unique_ptr<Ai::Engine> _engine;
	std::unique_ptr<Ai::Engine> _pluginEngine; // the plugin workshop
	bool _plugins = false;
	not_null<IconButton*> _settings;
	not_null<IconButton*> _clear;
	not_null<IconButton*> _close;
	not_null<QTextBrowser*> _chat;
	std::vector<not_null<Chip*>> _chips;
	std::vector<not_null<Chip*>> _pluginChips;
	not_null<Chip*> _mode;
	not_null<Input*> _input;
	not_null<IconButton*> _send;
	not_null<IconButton*> _stop;
	int _chipsHeight = 0;
	bool _renderQueued = false;
	rpl::event_stream<> _closeRequests;

};

void AiSettingsBox(not_null<Ui::GenericBox*> box);

// Opens the notes with the assistant, in the plugin workshop if asked.
void RequestAssistant(bool plugins);
[[nodiscard]] rpl::producer<bool> AssistantRequests();

} // namespace Xogram::Notes
