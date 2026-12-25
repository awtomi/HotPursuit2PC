// Memory card of the native runtime: the I/O side's card server (RPC 80000400, mcserv) served from a folder of ordinary
// files. Port 0 (slot 1) holds the card, backed by <saves>\mc0\; port 1 has no card, so the game never asks which one to use.
// The game's deletions are moved to <saves>\_deleted\ (recoverable) instead of being erased; icon.sys, which it deletes on
// every overwrite, goes to <saves>\_previous\ and is copied into _deleted\ with its folder. A file the game writes replaces
// the old one only when it is closed after writes that all succeeded; the old content is kept in <saves>\_previous\.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

namespace mc {

void SetRoot(const std::filesystem::path& savesFolder);
// One call of the card server: `send`/`recv` are guest buffers already bounds-checked by the caller (host pointers).
// Returns false when `fn` is not a card function (the caller keeps its default reply).
bool Service(std::uint32_t fn, const std::uint32_t* send, std::uint32_t sendSize, std::uint32_t* recv, std::uint32_t recvSize,
             std::uint8_t* ram, std::uint32_t ramSize);

// Files put in place after the game wrote them (main.cpp: the close question, E6).
unsigned CommittedWrites();

// Before the first command of a run that changes a file of the card (a delete, or opening it for writing), the whole card is
// copied to <saves>\backups\<date time> (before saving)\mc0, the newest 10 of which are kept. A failed copy never stops a save.
// The line to log about it, once; empty otherwise.
std::string TakeBackupReport();

// Development (stall_record.h, HP2_STALL_LOG): the time of one Service call, at refresh `refresh`; and once a save has been over for
// a second, the line with the time of each of its phases (empty otherwise).
void NoteCallTime(double ms, std::uint64_t refresh);
std::string TakeSaveTimes(std::uint64_t refresh);

}  // namespace mc
