/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/MSWindowsClipboardFilesConverter.h"

#include "base/Log.h"
#include "deskflow/FileClipboard.h"

#include <shellapi.h>
#include <shlobj.h>

#include <cstring>
#include <filesystem>
#include <vector>

using deskflow::FileClipboard;

IClipboard::Format MSWindowsClipboardFilesConverter::getFormat() const
{
  return IClipboard::Format::Files;
}

UINT MSWindowsClipboardFilesConverter::getWin32Format() const
{
  return CF_HDROP;
}

HANDLE MSWindowsClipboardFilesConverter::fromIClipboard(const std::string &data) const
{
  const auto paths = FileClipboard::unpack(data);
  if (paths.empty())
    return nullptr;

  // DROPFILES followed by a double-NUL terminated list of wide paths
  std::wstring list;
  for (const auto &path : paths) {
    list += path.wstring();
    list.push_back(L'\0');
  }
  list.push_back(L'\0');

  const size_t listBytes = list.size() * sizeof(wchar_t);
  HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE | GMEM_ZEROINIT, sizeof(DROPFILES) + listBytes);
  if (handle == nullptr)
    return nullptr;

  auto *dropFiles = static_cast<DROPFILES *>(GlobalLock(handle));
  if (dropFiles == nullptr) {
    GlobalFree(handle);
    return nullptr;
  }
  dropFiles->pFiles = sizeof(DROPFILES);
  dropFiles->fWide = TRUE;
  std::memcpy(reinterpret_cast<char *>(dropFiles) + sizeof(DROPFILES), list.data(), listBytes);
  GlobalUnlock(handle);

  LOG_DEBUG("put %zu received file(s) on the clipboard", paths.size());
  return handle;
}

std::string MSWindowsClipboardFilesConverter::toIClipboard(HANDLE data) const
{
  auto drop = static_cast<HDROP>(data);
  const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);

  std::vector<std::filesystem::path> paths;
  paths.reserve(count);
  for (UINT i = 0; i < count; ++i) {
    const UINT length = DragQueryFileW(drop, i, nullptr, 0);
    if (length == 0)
      continue;
    std::wstring path(length + 1, L'\0');
    DragQueryFileW(drop, i, path.data(), length + 1);
    path.resize(length);
    paths.emplace_back(path);
  }

  const auto packed = FileClipboard::pack(paths, FileClipboard::kMaxPackBytes);
  if (!packed)
    return {};
  LOG_DEBUG("read %zu copied file(s) from the clipboard, %zu bytes", paths.size(), packed->size());
  return *packed;
}
