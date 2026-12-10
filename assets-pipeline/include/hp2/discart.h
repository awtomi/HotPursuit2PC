// Frontend art lookup on the player's own disc: find a texture by NAME (never by absolute offset) and decode it to RGBA.
// Local use only: callers must keep the pixels in memory or under the player's own data folder, never in the repo or a release.
// Format notes and the candidate list: docs/research/disc-art.md.
#pragma once

#include <optional>
#include <string_view>

#include "hp2/fileset.h"
#include "hp2/tpk.h"

namespace hp2::discart {

struct Image {
  std::uint32_t w = 0, h = 0;
  std::vector<std::uint32_t> rgba;  // 0xAABBGGRR as the GS stores it: alpha 0..0x80 (0x80 = opaque)
};

// The ZDIR record of a path as the game spells it ("FRONTEND\FRONTB.BUN"), found through name_hash(); case-insensitive.
std::optional<ZdirRecord> find_record(const std::vector<ZdirRecord>& records, std::string_view path);

// Decodes the texture called `name` (case-insensitive) from the TPK chunks of `file` (a texture pack, or a bundle after LZC
// decompression). The first match wins. nullopt when absent or in a format the decoder does not cover.
std::optional<Image> decode_texture(ByteView file, std::string_view name);

// Opens `path` (e.g. "FRONTEND\FRONTB.BUN") through the fileset (LZC streams are decompressed) and decodes `texture` from it.
std::optional<Image> load_texture(const ZFileset& set, std::string_view path, std::string_view texture);

}  // namespace hp2::discart
