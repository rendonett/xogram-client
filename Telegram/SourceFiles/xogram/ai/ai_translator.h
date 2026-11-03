// This file is part of xogram, a fork of AyuGram Desktop.
//
// For license and copyright information please follow this link:
// https://github.com/AyuGram/AyuGramDesktop/blob/dev/LICENSE
#pragma once

#include "ayu/features/translator/implementations/base.h"

namespace Xogram::ChatAi {

// The translation provider "AI": messages go to the provider chosen in the
// AI settings, a batch at a time, with their formatting as HTML tags.
class AiTranslator final : public Ayu::Translator::BaseTranslator {
public:
	static AiTranslator &instance();

	void startTranslation(
		const Ayu::Translator::StartTranslationArgs &args) override;

private:
	AiTranslator() = default;

};

} // namespace Xogram::ChatAi
