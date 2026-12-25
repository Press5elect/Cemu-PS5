// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the virtual file layer without its network backends: for a PC build that has no libsmb2 and
// libnfs (ps5/tests/vfs/build-host-net.sh builds them). The console always has both.
#include "ps5_vfs.h"
#include "ps5_vfs_internal.h"

#include <cerrno>

namespace ps5vfs {

std::unique_ptr<Backend> CreateSMBBackend(const char*, std::string* error)
{
  if (error)
    *error = "built without libsmb2";
  errno = ENOSYS;
  return nullptr;
}

std::unique_ptr<Backend> CreateNFSBackend(const char*, std::string* error)
{
  if (error)
    *error = "built without libnfs";
  errno = ENOSYS;
  return nullptr;
}

} // namespace ps5vfs

PS5SharesProblem::Problem ps5vfs_list_smb_shares(const std::string&, const std::string&, const std::string&,
                                                 std::vector<std::string>* shares, std::string* detail)
{
  if (shares)
    shares->clear();
  if (detail)
    *detail = "built without libsmb2";
  return PS5SharesProblem::Problem::Other;
}

PS5SharesProblem::Problem ps5vfs_list_nfs_exports(const std::string&, std::vector<std::string>* exports, std::string* detail)
{
  if (exports)
    exports->clear();
  if (detail)
    *detail = "built without libnfs";
  return PS5SharesProblem::Problem::Other;
}

int ps5vfs_net_buffer_bytes(unsigned* connections)
{
  if (connections)
    *connections = 0;
  return -1;
}
