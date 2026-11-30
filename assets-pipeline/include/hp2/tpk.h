// EA "TPK" texture packs (chunk 0xB0300001, the files the fileset classifies as texture-pack, also embedded in some
// bundles): a list of records (name, size, GS format, offsets) and a data block. decode_tpk_texture() gives each texture as
// the native runtime's GS decodes it (RGBA, palette applied, GS alpha 0..0x80), so that texpack::Hash of the result is the
// texture's runtime identity. Format notes: docs/adr/0026-hd-textures-from-the-disc.md (appendix).
#pragma once

#include <string>
#include <vector>

#include "hp2/common.h"

namespace hp2 {

inline constexpr std::uint32_t kTpkChunkId = 0xB0300001u;

struct TpkTexture {
  std::string name;
  std::uint32_t nameHash = 0;
  std::uint32_t w = 0, h = 0;        // the real size (can be smaller than tw x th)
  std::uint32_t tw = 0, th = 0;      // the GS texture size (powers of two)
  std::uint32_t psm = 0;             // GS pixel format: 0x00 CT32, 0x13 T8, 0x14 T4
  std::uint64_t dataOff = 0;         // absolute offsets in the file
  std::uint64_t palOff = 0;
  std::uint32_t dataSize = 0;        // with mip levels
  std::uint32_t palSize = 0;
  std::uint32_t sharedWith = 0;      // hash of the record whose texels this one reuses (palette variant), or 0
  bool cropped() const { return w != tw || h != th; }
};

// Offsets of the top-level chunks with id 0xB0300001 in `file`.
std::vector<std::size_t> find_tpks(ByteView file);
// The records of the TPK chunk at `chunkOff` (empty when it is not one or is damaged).
std::vector<TpkTexture> parse_tpk(ByteView file, std::size_t chunkOff);
// Decodes level 0 into `rgba` (w x h). False when the format is not one the rule covers (PSM other than 0x00/0x13/0x14, a
// palette that is not 4 bytes per entry, offsets outside the file).
bool decode_tpk_texture(ByteView file, const TpkTexture& t, std::vector<std::uint32_t>& rgba);

}  // namespace hp2
