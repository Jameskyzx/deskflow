/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace deskflow {

//! Packs copied files into the IClipboard::Format::Files payload and back
/*!
The payload carries the files themselves, not only their paths, so that
a paste on another computer gets real local files.

Layout (all integers big endian):
  4 bytes   magic "DFFL"
  4 bytes   version (1)
  4 bytes   entry count n
  n entries:
    1 byte    kind (0 = file, 1 = directory)
    4 bytes   path length p
    p bytes   relative path, UTF-8, '/' separated
    8 bytes   content size s (0 for a directory)
    s bytes   content

Entries whose path has no '/' are the top-level items the user copied.
A directory entry always comes before the entries inside it.
*/
class FileClipboard
{
public:
  enum class Kind : uint8_t
  {
    File = 0,
    Directory = 1
  };

  //! Largest payload a platform clipboard packs when files are copied
  /*!
  The server's clipboard size limit still applies on top of this.
  */
  static constexpr size_t kMaxPackBytes = 512 * 1024 * 1024;

  struct Entry
  {
    Kind kind = Kind::File;
    std::string path; //!< relative, UTF-8, '/' separated
    std::string data; //!< file contents, empty for a directory
  };

  //! Pack the given files and folders (absolute local paths)
  /*!
  Folders are packed recursively. Symbolic links are followed only for
  the top-level paths; links found inside a folder are skipped.
  Returns std::nullopt if a path can't be read or the payload would be
  larger than \p maxBytes.
  */
  static std::optional<std::string> pack(const std::vector<std::filesystem::path> &paths, size_t maxBytes);

  //! Encode entries into the payload layout
  static std::string encode(const std::vector<Entry> &entries);

  //! Decode a payload, std::nullopt if it is malformed or unsafe
  /*!
  Rejects absolute paths, ".." or "." components, empty components,
  backslashes, colons and NUL bytes, so a peer can't write outside the
  folder it is unpacked into.
  */
  static std::optional<std::vector<Entry>> decode(const std::string &payload);

  //! Write a payload into a new folder below \p receiveRoot
  /*!
  Returns the absolute paths of the top-level items, ready to be put on
  the local clipboard as a file list. The same payload received twice
  (for instance once per screen switch) is unpacked only once and the
  earlier paths are returned, as long as they still exist.
  Returns an empty list on failure.
  */
  static std::vector<std::filesystem::path>
  unpack(const std::string &payload, const std::filesystem::path &receiveRoot);

  //! unpack() into defaultReceiveRoot()
  static std::vector<std::filesystem::path> unpack(const std::string &payload);

  //! Where received files go: <Downloads>/Deskflow Clipboard
  static std::filesystem::path defaultReceiveRoot();

  //! Check one relative path from a payload, see decode()
  static bool isSafeRelativePath(const std::string &path);

  //! Convert a UTF-8 string to a path, on every platform
  static std::filesystem::path fromUtf8(const std::string &utf8);

  //! Convert a path to a UTF-8 string, on every platform
  static std::string toUtf8(const std::filesystem::path &path);
};

} // namespace deskflow
