// The converter's "code" stage implementation (ADR 0009): links the
// translator (LLVM + LLD) and the reference core's state layout into the
// converter programs that are built with them.
#include "code_builder.h"

#include "hp2/convert.h"
#include "hp2/package.h"
#include "reference_layout.h"

namespace hp2 {

namespace {
// The level of the PC that builds the package (v3 where AVX2 exists, v2 otherwise, baseline below that); the identity includes
// it, so a package built on another PC is rebuilt. The game refuses a package above its CPU's level (native/src/main.cpp).
const char* CpuLevel() { return cpulevel::LevelName(cpulevel::HostLevel()); }
}

void register_translator() {
  CodeBuilder b;
  b.identity = [](ByteView elf) {
    Sha256 h;
    h.update(elf);
    return code_package_identity(h.finish(), hp2ref::ReferenceCodeLayout(), CpuLevel());
  };
  b.build = [](ByteView elf, const fs::path& dll, const std::function<void(std::string_view)>& log) {
    CodePackageOptions options;
    options.cpu = CpuLevel();
    options.log = log;
    build_code_package(elf, hp2ref::ReferenceCodeLayout(), dll, options);
  };
  register_code_builder(std::move(b));
}

}  // namespace hp2
