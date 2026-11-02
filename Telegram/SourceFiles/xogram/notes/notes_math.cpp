// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#include "xogram/notes/notes_math.h"

#include <QtCore/QRegularExpression>
#include <QtGui/QFontMetricsF>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>

namespace Xogram::Notes {
namespace {

struct Box {
	double width = 0.;
	double ascent = 0.;
	double descent = 0.;
	// Draws with the baseline's left end at `origin`.
	Fn<void(QPainter&, QPointF)> draw;
};

struct Style {
	double size = 16.;
	bool display = false;
	int level = 0;
	QColor color;
	QStringList families;
};

[[nodiscard]] Style Smaller(Style style) {
	style.level += 1;
	style.size = std::max(style.size * 0.72, 7.);
	style.display = false;
	return style;
}

[[nodiscard]] QFont FontFor(const Style &style, bool italic, bool bold = false) {
	auto font = QFont();
	font.setFamilies(style.families);
	font.setPixelSize(std::max(int(std::round(style.size)), 1));
	font.setItalic(italic);
	font.setBold(bold);
	return font;
}

[[nodiscard]] double Axis(const Style &style) {
	return QFontMetricsF(FontFor(style, false)).xHeight() * 0.5;
}

[[nodiscard]] Box Space(double width) {
	return Box{ .width = width, .draw = [](QPainter&, QPointF) {} };
}

[[nodiscard]] Box Text(
		const QString &text,
		const Style &style,
		bool italic,
		bool bold = false) {
	const auto font = FontFor(style, italic, bold);
	const auto metrics = QFontMetricsF(font);
	const auto tight = metrics.tightBoundingRect(text);
	auto result = Box{
		.width = metrics.horizontalAdvance(text) + (italic ? style.size * 0.04 : 0.),
		.ascent = std::max(-tight.top(), metrics.xHeight()),
		.descent = std::max(tight.bottom(), 0.),
	};
	const auto color = style.color;
	result.draw = [=](QPainter &p, QPointF origin) {
		p.setFont(font);
		p.setPen(color);
		p.drawText(origin, text);
	};
	return result;
}

[[nodiscard]] Box Row(std::vector<Box> boxes) {
	auto result = Box();
	for (const auto &box : boxes) {
		result.width += box.width;
		result.ascent = std::max(result.ascent, box.ascent);
		result.descent = std::max(result.descent, box.descent);
	}
	result.draw = [boxes = std::move(boxes)](QPainter &p, QPointF origin) {
		auto x = origin.x();
		for (const auto &box : boxes) {
			box.draw(p, QPointF(x, origin.y()));
			x += box.width;
		}
	};
	return result;
}

[[nodiscard]] Box Fraction(Box top, Box bottom, const Style &style) {
	const auto axis = Axis(style);
	const auto thickness = std::max(style.size * 0.05, 1.);
	const auto gap = style.size * (style.display ? 0.18 : 0.12);
	const auto pad = style.size * 0.12;
	const auto width = std::max(top.width, bottom.width) + 2 * pad;
	auto result = Box{
		.width = width + style.size * 0.1,
		.ascent = axis + thickness / 2. + gap + top.descent + top.ascent,
		.descent = std::max(
			-axis + thickness / 2. + gap + bottom.ascent + bottom.descent,
			0.),
	};
	const auto color = style.color;
	result.draw = [=](QPainter &p, QPointF origin) {
		const auto x = origin.x() + style.size * 0.05;
		const auto bar = origin.y() - axis;
		top.draw(p, QPointF(
			x + (width - top.width) / 2.,
			bar - thickness / 2. - gap - top.descent));
		bottom.draw(p, QPointF(
			x + (width - bottom.width) / 2.,
			bar + thickness / 2. + gap + bottom.ascent));
		p.fillRect(QRectF(x, bar - thickness / 2., width, thickness), color);
	};
	return result;
}

[[nodiscard]] Box Root(Box content, std::optional<Box> index, const Style &style) {
	const auto thickness = std::max(style.size * 0.05, 1.);
	const auto gap = style.size * 0.12;
	const auto sign = style.size * 0.55;
	const auto top = content.ascent + gap + thickness;
	const auto lead = index ? std::max(index->width - sign * 0.4, 0.) : 0.;
	auto result = Box{
		.width = lead + sign + content.width + style.size * 0.12,
		.ascent = std::max(top + thickness, index
			? (top * 0.6 + index->ascent + index->descent)
			: 0.),
		.descent = content.descent + thickness,
	};
	const auto color = style.color;
	result.draw = [=](QPainter &p, QPointF origin) {
		const auto x = origin.x() + lead;
		const auto y = origin.y();
		auto pen = QPen(color, thickness);
		pen.setJoinStyle(Qt::MiterJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		auto path = QPainterPath();
		path.moveTo(x, y - content.ascent * 0.35);
		path.lineTo(x + sign * 0.25, y - content.ascent * 0.45);
		path.lineTo(x + sign * 0.55, y + content.descent);
		path.lineTo(x + sign, y - top);
		path.lineTo(x + sign + content.width + style.size * 0.1, y - top);
		p.drawPath(path);
		content.draw(p, QPointF(x + sign + style.size * 0.05, y));
		if (index) {
			index->draw(p, QPointF(
				origin.x(),
				y - top * 0.55 - index->descent));
		}
	};
	return result;
}

[[nodiscard]] Box Scripts(
		Box base,
		std::optional<Box> sup,
		std::optional<Box> sub,
		const Style &style,
		bool limits) {
	if (!sup && !sub) {
		return base;
	}
	if (limits) {
		const auto gap = style.size * 0.12;
		const auto width = std::max({
			base.width,
			sup ? sup->width : 0.,
			sub ? sub->width : 0.,
		});
		auto result = Box{
			.width = width,
			.ascent = base.ascent
				+ (sup ? (gap + sup->descent + sup->ascent) : 0.),
			.descent = base.descent
				+ (sub ? (gap + sub->ascent + sub->descent) : 0.),
		};
		result.draw = [=](QPainter &p, QPointF origin) {
			base.draw(p, QPointF(origin.x() + (width - base.width) / 2., origin.y()));
			if (sup) {
				sup->draw(p, QPointF(
					origin.x() + (width - sup->width) / 2.,
					origin.y() - base.ascent - gap - sup->descent));
			}
			if (sub) {
				sub->draw(p, QPointF(
					origin.x() + (width - sub->width) / 2.,
					origin.y() + base.descent + gap + sub->ascent));
			}
		};
		return result;
	}
	const auto up = sup
		? std::max(base.ascent - sup->ascent * 0.45, style.size * 0.38)
		: 0.;
	auto down = sub
		? std::max(base.descent + sub->ascent * 0.25, style.size * 0.2)
		: 0.;
	if (sup && sub) {
		const auto clash = (sup->descent + sub->ascent + style.size * 0.1)
			- (up + down);
		if (clash > 0) {
			down += clash;
		}
	}
	const auto scripts = std::max(sup ? sup->width : 0., sub ? sub->width : 0.);
	const auto skip = style.size * 0.04;
	auto result = Box{
		.width = base.width + skip + scripts + style.size * 0.04,
		.ascent = std::max(base.ascent, sup ? (up + sup->ascent) : 0.),
		.descent = std::max(base.descent, sub ? (down + sub->descent) : 0.),
	};
	result.draw = [=](QPainter &p, QPointF origin) {
		base.draw(p, origin);
		const auto x = origin.x() + base.width + skip;
		if (sup) {
			sup->draw(p, QPointF(x, origin.y() - up));
		}
		if (sub) {
			sub->draw(p, QPointF(x, origin.y() + down));
		}
	};
	return result;
}

[[nodiscard]] Box Delimited(
		Box content,
		QString left,
		QString right,
		const Style &style) {
	const auto axis = Axis(style);
	const auto half = std::max(content.ascent - axis, content.descent + axis);
	const auto height = std::max(half * 2. * 1.08, style.size);
	auto delimiter = [&](const QString &symbol) -> Box {
		if (symbol.isEmpty() || symbol == u"."_q) {
			return Space(style.size * 0.05);
		}
		auto big = style;
		const auto metrics = QFontMetricsF(FontFor(style, false));
		const auto glyph = metrics.tightBoundingRect(symbol).height();
		big.size = style.size * std::max(height / std::max(glyph, 1.), 1.);
		auto box = Text(symbol, big, false);
		const auto font = FontFor(big, false);
		const auto tight = QFontMetricsF(font).tightBoundingRect(symbol);
		// Centered on the axis.
		const auto shift = (tight.top() + tight.bottom()) / 2. + axis;
		const auto color = style.color;
		box.ascent = height / 2. + axis;
		box.descent = std::max(height / 2. - axis, 0.);
		box.width += style.size * 0.06;
		box.draw = [=](QPainter &p, QPointF origin) {
			p.setFont(font);
			p.setPen(color);
			p.drawText(
				QPointF(origin.x() + style.size * 0.03, origin.y() - shift),
				symbol);
		};
		return box;
	};
	return Row({ delimiter(left), content, delimiter(right) });
}

[[nodiscard]] Box Accent(Box content, const QString &kind, const Style &style) {
	const auto thickness = std::max(style.size * 0.05, 1.);
	const auto gap = style.size * 0.1;
	const auto room = style.size * 0.22;
	auto result = content;
	result.ascent = content.ascent + gap + room;
	const auto under = (kind == u"underline"_q);
	if (under) {
		result.ascent = content.ascent;
		result.descent = content.descent + gap + thickness;
	}
	const auto color = style.color;
	result.draw = [=](QPainter &p, QPointF origin) {
		content.draw(p, origin);
		const auto x0 = origin.x();
		const auto x1 = origin.x() + content.width;
		const auto y = origin.y() - content.ascent - gap;
		auto pen = QPen(color, thickness);
		pen.setCapStyle(Qt::RoundCap);
		pen.setJoinStyle(Qt::RoundJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		const auto mid = (x0 + x1) / 2.;
		if (kind == u"bar"_q || kind == u"overline"_q) {
			p.drawLine(QPointF(x0, y - room * 0.3), QPointF(x1, y - room * 0.3));
		} else if (under) {
			const auto low = origin.y() + content.descent + gap;
			p.drawLine(QPointF(x0, low), QPointF(x1, low));
		} else if (kind == u"vec"_q) {
			const auto line = y - room * 0.4;
			p.drawLine(QPointF(x0, line), QPointF(x1, line));
			p.drawLine(QPointF(x1, line), QPointF(x1 - room * 0.5, line - room * 0.35));
			p.drawLine(QPointF(x1, line), QPointF(x1 - room * 0.5, line + room * 0.35));
		} else if (kind == u"hat"_q || kind == u"widehat"_q) {
			p.drawPolyline(QPolygonF{
				QPointF(mid - room * 0.6, y),
				QPointF(mid, y - room * 0.7),
				QPointF(mid + room * 0.6, y),
			});
		} else if (kind == u"tilde"_q || kind == u"widetilde"_q) {
			auto path = QPainterPath(QPointF(mid - room * 0.7, y - room * 0.2));
			path.cubicTo(
				QPointF(mid - room * 0.3, y - room * 0.8),
				QPointF(mid + room * 0.3, y + room * 0.3),
				QPointF(mid + room * 0.7, y - room * 0.4));
			p.drawPath(path);
		} else if (kind == u"dot"_q || kind == u"ddot"_q) {
			p.setBrush(color);
			p.setPen(Qt::NoPen);
			const auto r = thickness * 1.1;
			if (kind == u"dot"_q) {
				p.drawEllipse(QPointF(mid, y - room * 0.35), r, r);
			} else {
				p.drawEllipse(QPointF(mid - r * 2, y - room * 0.35), r, r);
				p.drawEllipse(QPointF(mid + r * 2, y - room * 0.35), r, r);
			}
		}
	};
	return result;
}

[[nodiscard]] const base::flat_map<QString, QString> &Symbols() {
	static const auto result = base::flat_map<QString, QString>{
		{ u"alpha"_q, u"α"_q }, { u"beta"_q, u"β"_q }, { u"gamma"_q, u"γ"_q },
		{ u"delta"_q, u"δ"_q }, { u"epsilon"_q, u"ϵ"_q }, { u"varepsilon"_q, u"ε"_q },
		{ u"zeta"_q, u"ζ"_q }, { u"eta"_q, u"η"_q }, { u"theta"_q, u"θ"_q },
		{ u"vartheta"_q, u"ϑ"_q }, { u"iota"_q, u"ι"_q }, { u"kappa"_q, u"κ"_q },
		{ u"lambda"_q, u"λ"_q }, { u"mu"_q, u"μ"_q }, { u"nu"_q, u"ν"_q },
		{ u"xi"_q, u"ξ"_q }, { u"pi"_q, u"π"_q }, { u"varpi"_q, u"ϖ"_q },
		{ u"rho"_q, u"ρ"_q }, { u"varrho"_q, u"ϱ"_q }, { u"sigma"_q, u"σ"_q },
		{ u"varsigma"_q, u"ς"_q }, { u"tau"_q, u"τ"_q }, { u"upsilon"_q, u"υ"_q },
		{ u"phi"_q, u"ϕ"_q }, { u"varphi"_q, u"φ"_q }, { u"chi"_q, u"χ"_q },
		{ u"psi"_q, u"ψ"_q }, { u"omega"_q, u"ω"_q },
		{ u"Gamma"_q, u"Γ"_q }, { u"Delta"_q, u"Δ"_q }, { u"Theta"_q, u"Θ"_q },
		{ u"Lambda"_q, u"Λ"_q }, { u"Xi"_q, u"Ξ"_q }, { u"Pi"_q, u"Π"_q },
		{ u"Sigma"_q, u"Σ"_q }, { u"Upsilon"_q, u"Υ"_q }, { u"Phi"_q, u"Φ"_q },
		{ u"Psi"_q, u"Ψ"_q }, { u"Omega"_q, u"Ω"_q },
		{ u"leq"_q, u"≤"_q }, { u"le"_q, u"≤"_q }, { u"geq"_q, u"≥"_q },
		{ u"ge"_q, u"≥"_q }, { u"neq"_q, u"≠"_q }, { u"ne"_q, u"≠"_q },
		{ u"approx"_q, u"≈"_q }, { u"equiv"_q, u"≡"_q }, { u"sim"_q, u"∼"_q },
		{ u"simeq"_q, u"≃"_q }, { u"cong"_q, u"≅"_q }, { u"propto"_q, u"∝"_q },
		{ u"ll"_q, u"≪"_q }, { u"gg"_q, u"≫"_q },
		{ u"in"_q, u"∈"_q }, { u"notin"_q, u"∉"_q }, { u"ni"_q, u"∋"_q },
		{ u"subset"_q, u"⊂"_q }, { u"subseteq"_q, u"⊆"_q }, { u"supset"_q, u"⊃"_q },
		{ u"supseteq"_q, u"⊇"_q }, { u"cup"_q, u"∪"_q }, { u"cap"_q, u"∩"_q },
		{ u"setminus"_q, u"∖"_q }, { u"emptyset"_q, u"∅"_q }, { u"varnothing"_q, u"∅"_q },
		{ u"to"_q, u"→"_q }, { u"rightarrow"_q, u"→"_q }, { u"leftarrow"_q, u"←"_q },
		{ u"gets"_q, u"←"_q }, { u"leftrightarrow"_q, u"↔"_q },
		{ u"Rightarrow"_q, u"⇒"_q }, { u"implies"_q, u"⇒"_q },
		{ u"Leftarrow"_q, u"⇐"_q }, { u"Leftrightarrow"_q, u"⇔"_q },
		{ u"iff"_q, u"⇔"_q }, { u"mapsto"_q, u"↦"_q }, { u"uparrow"_q, u"↑"_q },
		{ u"downarrow"_q, u"↓"_q }, { u"longrightarrow"_q, u"⟶"_q },
		{ u"infty"_q, u"∞"_q }, { u"partial"_q, u"∂"_q }, { u"nabla"_q, u"∇"_q },
		{ u"cdot"_q, u"⋅"_q }, { u"times"_q, u"×"_q }, { u"div"_q, u"÷"_q },
		{ u"pm"_q, u"±"_q }, { u"mp"_q, u"∓"_q }, { u"circ"_q, u"∘"_q },
		{ u"ast"_q, u"∗"_q }, { u"star"_q, u"⋆"_q }, { u"bullet"_q, u"∙"_q },
		{ u"oplus"_q, u"⊕"_q }, { u"otimes"_q, u"⊗"_q },
		{ u"ldots"_q, u"…"_q }, { u"dots"_q, u"…"_q }, { u"cdots"_q, u"⋯"_q },
		{ u"vdots"_q, u"⋮"_q }, { u"ddots"_q, u"⋱"_q },
		{ u"forall"_q, u"∀"_q }, { u"exists"_q, u"∃"_q }, { u"nexists"_q, u"∄"_q },
		{ u"neg"_q, u"¬"_q }, { u"lnot"_q, u"¬"_q }, { u"land"_q, u"∧"_q },
		{ u"wedge"_q, u"∧"_q }, { u"lor"_q, u"∨"_q }, { u"vee"_q, u"∨"_q },
		{ u"angle"_q, u"∠"_q }, { u"degree"_q, u"°"_q }, { u"prime"_q, u"′"_q },
		{ u"ell"_q, u"ℓ"_q }, { u"hbar"_q, u"ℏ"_q }, { u"Re"_q, u"ℜ"_q },
		{ u"Im"_q, u"ℑ"_q }, { u"aleph"_q, u"ℵ"_q }, { u"perp"_q, u"⊥"_q },
		{ u"parallel"_q, u"∥"_q }, { u"mid"_q, u"∣"_q }, { u"triangle"_q, u"△"_q },
		{ u"langle"_q, u"⟨"_q }, { u"rangle"_q, u"⟩"_q }, { u"lfloor"_q, u"⌊"_q },
		{ u"rfloor"_q, u"⌋"_q }, { u"lceil"_q, u"⌈"_q }, { u"rceil"_q, u"⌉"_q },
		{ u"vert"_q, u"|"_q }, { u"Vert"_q, u"‖"_q }, { u"|"_q, u"‖"_q },
		{ u"{"_q, u"{"_q }, { u"}"_q, u"}"_q }, { u"$"_q, u"$"_q }, { u"%"_q, u"%"_q },
		{ u"#"_q, u"#"_q }, { u"&"_q, u"&"_q }, { u"_"_q, u"_"_q },
	};
	return result;
}

[[nodiscard]] const base::flat_map<QString, QString> &BigOperators() {
	static const auto result = base::flat_map<QString, QString>{
		{ u"sum"_q, u"∑"_q }, { u"prod"_q, u"∏"_q }, { u"coprod"_q, u"∐"_q },
		{ u"int"_q, u"∫"_q }, { u"iint"_q, u"∬"_q }, { u"iiint"_q, u"∭"_q },
		{ u"oint"_q, u"∮"_q }, { u"bigcup"_q, u"⋃"_q }, { u"bigcap"_q, u"⋂"_q },
		{ u"bigoplus"_q, u"⨁"_q }, { u"bigotimes"_q, u"⨂"_q },
	};
	return result;
}

[[nodiscard]] bool IsRelation(const QString &symbol) {
	static const auto relations = QString::fromUtf8(
		"=<>≤≥≠≈≡∼≃≅∝≪≫∈∉∋⊂⊆⊃⊇→←↔⇒⇐⇔↦⟶∣∥⊥:");
	return symbol.size() == 1 && relations.contains(symbol[0]);
}

[[nodiscard]] bool IsBinary(const QString &symbol) {
	static const auto binaries = QString::fromUtf8("+−±∓×÷⋅∘∗⋆∙⊕⊗∪∩∖∧∨");
	return symbol.size() == 1 && binaries.contains(symbol[0]);
}

[[nodiscard]] QString DoubleStruck(QChar c) {
	static const auto special = base::flat_map<QChar, QString>{
		{ 'C', u"ℂ"_q }, { 'H', u"ℍ"_q }, { 'N', u"ℕ"_q }, { 'P', u"ℙ"_q },
		{ 'Q', u"ℚ"_q }, { 'R', u"ℝ"_q }, { 'Z', u"ℤ"_q },
	};
	if (const auto i = special.find(c); i != end(special)) {
		return i->second;
	} else if (c >= 'A' && c <= 'Z') {
		return QString::fromUcs4(std::array<char32_t, 1>{
			char32_t(0x1D538 + (c.unicode() - 'A')) }.data(), 1);
	}
	return QString(c);
}

class Parser final {
public:
	explicit Parser(const QString &tex) : _s(tex) {
	}

	Box parse(const Style &style) {
		return list(style, QChar());
	}

private:
	struct Item {
		Box box;
		std::optional<Box> sup;
		std::optional<Box> sub;
		bool limits = false;
		enum class Kind {
			Ordinary,
			Binary,
			Relation,
			Operator,
		} kind = Kind::Ordinary;
	};

	[[nodiscard]] bool atEnd() const {
		return _i >= _s.size();
	}

	void skipSpaces() {
		while (!atEnd() && _s[_i].isSpace()) {
			++_i;
		}
	}

	[[nodiscard]] QString command() {
		// After the backslash: letters, or one other character.
		auto result = QString();
		if (atEnd()) {
			return result;
		}
		if (!_s[_i].isLetter()) {
			return QString(_s[_i++]);
		}
		while (!atEnd() && _s[_i].isLetter()) {
			result += _s[_i++];
		}
		return result;
	}

	// An argument: {group} or a single token.
	Box argument(const Style &style) {
		skipSpaces();
		if (atEnd()) {
			return Space(0.);
		}
		if (_s[_i] == '{') {
			++_i;
			return list(style, '}');
		}
		auto items = std::vector<Item>();
		token(style, items);
		return items.empty() ? Space(0.) : items.back().box;
	}

	[[nodiscard]] QString rawArgument() {
		skipSpaces();
		if (atEnd()) {
			return QString();
		}
		if (_s[_i] != '{') {
			return QString(_s[_i++]);
		}
		auto depth = 0;
		auto result = QString();
		for (++_i; !atEnd(); ++_i) {
			if (_s[_i] == '{') {
				++depth;
			} else if (_s[_i] == '}') {
				if (!depth--) {
					++_i;
					break;
				}
			}
			result += _s[_i];
		}
		return result;
	}

	[[nodiscard]] QString delimiter() {
		skipSpaces();
		if (atEnd()) {
			return QString();
		}
		if (_s[_i] == '\\') {
			++_i;
			const auto name = command();
			const auto i = Symbols().find(name);
			return (i != end(Symbols())) ? i->second : QString();
		}
		return QString(_s[_i++]);
	}

	void symbol(
			const QString &text,
			const Style &style,
			std::vector<Item> &items,
			bool italic) {
		const auto kind = IsRelation(text)
			? Item::Kind::Relation
			: IsBinary(text)
			? Item::Kind::Binary
			: Item::Kind::Ordinary;
		items.push_back({ .box = Text(text, style, italic), .kind = kind });
	}

	void token(const Style &style, std::vector<Item> &items) {
		const auto c = _s[_i];
		if (c == '{') {
			++_i;
			items.push_back({ .box = list(style, '}') });
		} else if (c == '^' || c == '_') {
			++_i;
			auto script = argument(Smaller(style));
			if (items.empty()) {
				items.push_back({ .box = Space(0.) });
			}
			((c == '^') ? items.back().sup : items.back().sub) = std::move(script);
		} else if (c == '\'') {
			++_i;
			if (items.empty()) {
				items.push_back({ .box = Space(0.) });
			}
			items.back().sup = Text(u"′"_q, Smaller(style), false);
		} else if (c == '\\') {
			++_i;
			commandToken(command(), style, items);
		} else if (c.isLetter()) {
			++_i;
			symbol(QString(c), style, items, true);
		} else if (c == '-') {
			++_i;
			symbol(u"−"_q, style, items, false);
		} else if (c == '*') {
			++_i;
			symbol(u"∗"_q, style, items, false);
		} else if (c == '&') {
			++_i; // alignment points: just a gap
			items.push_back({ .box = Space(style.size * 0.3) });
		} else {
			++_i;
			symbol(QString(c), style, items, false);
		}
	}

	void commandToken(
			const QString &name,
			const Style &style,
			std::vector<Item> &items) {
		const auto em = style.size;
		if (name == u","_q || name == u":"_q || name == u">"_q || name == u";"_q
			|| name == u"!"_q || name == u"quad"_q || name == u"qquad"_q
			|| name == u" "_q) {
			const auto width = (name == u","_q) ? em / 6.
				: (name == u":"_q || name == u">"_q) ? em * 4. / 18.
				: (name == u";"_q) ? em * 5. / 18.
				: (name == u"!"_q) ? -em / 6.
				: (name == u"quad"_q) ? em
				: (name == u"qquad"_q) ? em * 2.
				: em / 4.;
			items.push_back({ .box = Space(width) });
		} else if (name == u"\\"_q || name == u"newline"_q) {
			items.push_back({ .box = Space(em) });
		} else if (name == u"frac"_q || name == u"dfrac"_q || name == u"tfrac"_q
			|| name == u"binom"_q) {
			auto inner = (name == u"dfrac"_q) ? style : Smaller(style);
			if (style.display && name == u"frac"_q) {
				inner = style;
				inner.display = false;
				inner.size = style.size * 0.92;
			}
			auto top = argument(inner);
			auto bottom = argument(inner);
			if (name == u"binom"_q) {
				auto stack = Fraction(top, bottom, style);
				const auto draw = stack.draw;
				const auto axis = Axis(style);
				const auto thickness = std::max(style.size * 0.05, 1.);
				stack.draw = [=](QPainter &p, QPointF origin) {
					draw(p, origin);
					// Hide the bar: a binomial has none.
					p.setCompositionMode(QPainter::CompositionMode_Clear);
					p.fillRect(QRectF(
						origin.x(),
						origin.y() - axis - thickness,
						stack.width,
						thickness * 2.), Qt::transparent);
					p.setCompositionMode(QPainter::CompositionMode_SourceOver);
				};
				items.push_back({
					.box = Delimited(stack, u"("_q, u")"_q, style),
				});
			} else {
				items.push_back({ .box = Fraction(top, bottom, style) });
			}
		} else if (name == u"sqrt"_q) {
			skipSpaces();
			auto index = std::optional<Box>();
			if (!atEnd() && _s[_i] == '[') {
				++_i;
				index = list(Smaller(Smaller(style)), ']');
			}
			auto content = argument(style);
			items.push_back({ .box = Root(content, index, style) });
		} else if (name == u"text"_q || name == u"textrm"_q || name == u"mathrm"_q
			|| name == u"operatorname"_q || name == u"textit"_q
			|| name == u"textbf"_q || name == u"mathbf"_q || name == u"mathit"_q
			|| name == u"mathsf"_q || name == u"mbox"_q) {
			const auto text = rawArgument();
			const auto italic = (name == u"textit"_q || name == u"mathit"_q);
			const auto bold = (name == u"textbf"_q || name == u"mathbf"_q);
			if (name == u"mathbf"_q || name == u"mathrm"_q || name == u"mathit"_q) {
				// Math inside: parse, then restyle letters.
				auto inner = Parser(text);
				auto box = inner.parse(style);
				if (!bold) {
					items.push_back({ .box = Text(text, style, italic, bold) });
				} else {
					items.push_back({ .box = Text(text, style, false, true) });
				}
				(void)box;
			} else {
				items.push_back({ .box = Text(text, style, italic, bold) });
			}
			if (name == u"operatorname"_q) {
				items.back().kind = Item::Kind::Operator;
			}
		} else if (name == u"mathbb"_q) {
			auto text = QString();
			for (const auto ch : rawArgument()) {
				text += DoubleStruck(ch);
			}
			items.push_back({ .box = Text(text, style, false) });
		} else if (name == u"mathcal"_q || name == u"mathscr"_q) {
			auto text = QString();
			for (const auto ch : rawArgument()) {
				text += (ch >= 'A' && ch <= 'Z')
					? QString::fromUcs4(std::array<char32_t, 1>{
						char32_t(0x1D4D0 + (ch.unicode() - 'A')) }.data(), 1)
					: QString(ch);
			}
			items.push_back({ .box = Text(text, style, false) });
		} else if (name == u"left"_q) {
			const auto open = delimiter();
			auto content = list(style, QChar(), true);
			const auto close = delimiter();
			items.push_back({ .box = Delimited(content, open, close, style) });
		} else if (name == u"right"_q) {
			_rightSeen = true;
		} else if (name.startsWith(u"big"_q) || name.startsWith(u"Big"_q)) {
			// \big( \Big] \bigg\{ \Bigg|: a delimiter of a fixed size.
			const auto factor = name.startsWith(u"Bigg"_q) ? 2.6
				: name.startsWith(u"bigg"_q) ? 2.1
				: name.startsWith(u"Big"_q) ? 1.6
				: 1.25;
			const auto symbol = delimiter();
			if (!symbol.isEmpty() && symbol != u"."_q) {
				auto height = Box{
					.width = 0.,
					.ascent = Axis(style) + style.size * factor / 2.,
					.descent = std::max(style.size * factor / 2. - Axis(style), 0.),
					.draw = [](QPainter&, QPointF) {},
				};
				auto box = Delimited(height, symbol, QString(), style);
				items.push_back({
					.box = std::move(box),
					.kind = (name.endsWith('m') ? Item::Kind::Relation
						: Item::Kind::Ordinary),
				});
			}
		} else if (name == u"hat"_q || name == u"widehat"_q || name == u"bar"_q
			|| name == u"overline"_q || name == u"vec"_q || name == u"tilde"_q
			|| name == u"widetilde"_q || name == u"dot"_q || name == u"ddot"_q
			|| name == u"underline"_q) {
			items.push_back({ .box = Accent(argument(style), name, style) });
		} else if (BigOperators().contains(name)) {
			auto big = style;
			big.size = style.size * (style.display ? 1.6 : 1.2);
			auto box = Text(BigOperators().find(name)->second, big, false);
			// Centered on the axis.
			const auto axis = Axis(style);
			const auto shift = (box.ascent - box.descent) / 2. - axis;
			const auto draw = box.draw;
			box.draw = [=](QPainter &p, QPointF origin) {
				draw(p, QPointF(origin.x(), origin.y() + shift));
			};
			box.ascent -= shift;
			box.descent += shift;
			const auto integral = name.contains(u"int"_q);
			items.push_back({
				.box = std::move(box),
				.limits = style.display && !integral,
				.kind = Item::Kind::Operator,
			});
		} else if (name == u"lim"_q || name == u"max"_q || name == u"min"_q
			|| name == u"sup"_q || name == u"inf"_q || name == u"det"_q
			|| name == u"gcd"_q || name == u"liminf"_q || name == u"limsup"_q) {
			items.push_back({
				.box = Text(name, style, false),
				.limits = style.display,
				.kind = Item::Kind::Operator,
			});
		} else if (name == u"sin"_q || name == u"cos"_q || name == u"tan"_q
			|| name == u"cot"_q || name == u"sec"_q || name == u"csc"_q
			|| name == u"arcsin"_q || name == u"arccos"_q || name == u"arctan"_q
			|| name == u"sinh"_q || name == u"cosh"_q || name == u"tanh"_q
			|| name == u"log"_q || name == u"ln"_q || name == u"lg"_q
			|| name == u"exp"_q || name == u"deg"_q || name == u"dim"_q
			|| name == u"ker"_q || name == u"arg"_q || name == u"Pr"_q
			|| name == u"mod"_q) {
			items.push_back({
				.box = Text(name, style, false),
				.kind = Item::Kind::Operator,
			});
		} else if (const auto i = Symbols().find(name); i != end(Symbols())) {
			const auto greekLower = (name.size() > 1)
				&& name[0].isLower()
				&& i->second.size() == 1
				&& i->second[0].unicode() >= 0x3B1
				&& i->second[0].unicode() <= 0x3F5;
			symbol(i->second, style, items, greekLower);
		} else if (name.isEmpty()) {
		} else {
			auto unknown = style;
			unknown.color = QColor(0xe0, 0x50, 0x50);
			items.push_back({ .box = Text(u"\\"_q + name, unknown, false) });
		}
	}

	Box list(const Style &style, QChar until, bool leftRight = false) {
		auto items = std::vector<Item>();
		while (!atEnd()) {
			skipSpaces();
			if (atEnd()) {
				break;
			}
			if (!until.isNull() && _s[_i] == until) {
				++_i;
				break;
			}
			if (until.isNull() && _s[_i] == '}') {
				++_i; // stray brace
				continue;
			}
			token(style, items);
			if (leftRight && _rightSeen) {
				_rightSeen = false;
				break;
			}
		}
		// Spacing like TeX's: around relations and binary operators.
		auto boxes = std::vector<Box>();
		const auto em = style.size;
		const auto scale = style.level ? 0.5 : 1.;
		for (auto i = 0; i != int(items.size()); ++i) {
			auto &item = items[i];
			const auto spaced = (item.kind == Item::Kind::Relation)
				? em * 5. / 18.
				: (item.kind == Item::Kind::Binary && i > 0)
				? em * 4. / 18.
				: 0.;
			if (spaced > 0. && !boxes.empty()) {
				boxes.push_back(Space(spaced * scale));
			}
			boxes.push_back(Scripts(
				std::move(item.box),
				std::move(item.sup),
				std::move(item.sub),
				style,
				item.limits));
			if (spaced > 0. && i + 1 < int(items.size())) {
				boxes.push_back(Space(spaced * scale));
			} else if (item.kind == Item::Kind::Operator
				&& i + 1 < int(items.size())) {
				boxes.push_back(Space(em / 6.));
			}
		}
		return Row(std::move(boxes));
	}

	const QString _s;
	int _i = 0;
	bool _rightSeen = false;

};

} // namespace

QImage RenderMath(
		const QString &tex,
		const QFont &font,
		QColor color,
		bool display,
		double ratio) {
	auto style = Style{
		.size = font.pixelSize() > 0
			? font.pixelSize() * (display ? 1.25 : 1.1)
			: 18.,
		.display = display,
		.color = color,
		.families = {
			u"STIX Two Math"_q,
			u"Latin Modern Math"_q,
			u"Cambria Math"_q,
			u"STIX Two Text"_q,
			u"DejaVu Serif"_q,
			u"Noto Serif"_q,
			u"Times New Roman"_q,
			u"serif"_q,
		},
	};
	auto parser = Parser(tex.trimmed());
	const auto box = parser.parse(style);
	const auto pad = style.size * 0.25;
	const auto size = QSizeF(
		std::max(box.width, 1.) + pad * 2,
		box.ascent + box.descent + pad * 2);
	auto result = QImage(
		(size * ratio).toSize(),
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(ratio);
	result.fill(Qt::transparent);
	auto p = QPainter(&result);
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::TextAntialiasing);
	box.draw(p, QPointF(pad, pad + box.ascent));
	p.end();
	return result;
}

std::vector<MathSpan> FindMath(const QString &line) {
	auto result = std::vector<MathSpan>();
	if (!line.contains('$')) {
		return result;
	}
	static const auto display = QRegularExpression(u"\\$\\$(.+?)\\$\\$"_q);
	static const auto inline_ = QRegularExpression(
		u"(?<![\\\\$])\\$(?=\\S)([^$\\n]+?)(?<=\\S)\\$(?![\\d$])"_q);
	auto taken = std::vector<bool>(line.size(), false);
	auto it = display.globalMatch(line);
	while (it.hasNext()) {
		const auto m = it.next();
		result.push_back({
			int(m.capturedStart()),
			int(m.capturedLength()),
			m.captured(1),
			true,
		});
		for (auto i = m.capturedStart(); i != m.capturedEnd(); ++i) {
			taken[i] = true;
		}
	}
	it = inline_.globalMatch(line);
	while (it.hasNext()) {
		const auto m = it.next();
		if (taken[m.capturedStart()] || taken[m.capturedEnd() - 1]) {
			continue;
		}
		result.push_back({
			int(m.capturedStart()),
			int(m.capturedLength()),
			m.captured(1),
			false,
		});
	}
	ranges::sort(result, ranges::less(), &MathSpan::from);
	return result;
}

} // namespace Xogram::Notes
