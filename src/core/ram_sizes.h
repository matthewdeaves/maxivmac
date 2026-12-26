/*
	ram_sizes.h

	The --ram sizes each model really boots with.  A size not listed here is
	refused: the guest would find less memory than was asked for, or none.
	Each entry was checked by booting the model and reading the guest's MemTop
	($108) afterwards.
*/

#pragma once
#include "core/model_defs.h"

#include <array>
#include <bit>
#include <cstdint>

struct RamSizes
{
	MacModel model;
	// The sizes in MB, OR-ed together (each is a power of two); 0: fixed memory
	uint32_t set;

	constexpr bool has(uint32_t mb) const { return std::has_single_bit(mb) && (set & mb) != 0; }
};

// clang-format off
inline constexpr std::array<RamSizes, kModelDefs.size()> kRamSizes = {{
	{MacModel::Twig43,   0},
	{MacModel::Twiggy,   0},
	{MacModel::Mac128K,  0},
	{MacModel::Mac512Ke, 1 | 2 | 4},
	{MacModel::Kanji,    1 | 2 | 4},
	{MacModel::Plus,     1 | 2 | 4},
	{MacModel::SE,       1 | 2 | 4},
	{MacModel::SEFDHD,   1 | 2 | 4},
	{MacModel::Classic,  1 | 2 | 4},
	{MacModel::PB100,    1 | 2 | 4},
	{MacModel::II,       2 | 8 | 32 | 128},
	{MacModel::IIx,      2 | 8 | 32 | 128},
}};
// clang-format on

// One row per model, in kModelDefs' order, and a model's own size (if whole MB
// and not fixed) among its sizes.
constexpr bool RamSizesMatchModels()
{
	for (size_t i = 0; i < kModelDefs.size(); ++i)
	{
		const uint32_t mb = (kModelDefs[i].ramASize + kModelDefs[i].ramBSize) >> 20;
		if (kRamSizes[i].model != kModelDefs[i].id) return false;
		if (static_cast<size_t>(kRamSizes[i].model) != i) return false; // indexed by model
		if (kRamSizes[i].set != 0 && mb != 0 && !kRamSizes[i].has(mb)) return false;
	}
	return true;
}
static_assert(RamSizesMatchModels(), "kRamSizes does not match kModelDefs");
