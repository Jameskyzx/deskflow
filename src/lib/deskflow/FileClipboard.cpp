/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "deskflow/FileClipboard.h"

#include "base/Log.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QStandardPaths>

#include <algorithm>
#include <fstream>
#include <mutex>
#include <system_error>

namespace fs = std::filesystem;

namespace deskflow {

namespace {

constexpr char kMagic[4] = {'D', 'F', 'F', 'L'};
constexpr uint32_t kVersion = 1;

void writeU32(std::string &out, uint32_t v)
{
  out.push_back(static_cast<char>((v >> 24) & 0xff));
  out.push_back(static_cast<char>((v >> 16) & 0xff));
  out.push_back(static_cast<char>((v >> 8) & 0xff));
  out.push_back(static_cast<char>(v & 0xff));
}

void writeU64(std::string &out, uint64_t v)
{
  writeU32(out, static_cast<uint32_t>(v >> 32));
  writeU32(out, static_cast<uint32_t>(v & 0xffffffffu));
}

class Reader
{
public:
  explicit Reader(const std::string &data) : m_data(data)
  {
  }

  bool u8(uint8_t &v)
  {
    if (remaining() < 1)
      return false;
    v = static_cast<uint8_t>(m_data[m_pos++]);
    return true;
  }

  bool u32(uint32_t &v)
  {
    if (remaining() < 4)
      return false;
    v = 0;
    for (int i = 0; i < 4; ++i)
      v = (v << 8) | static_cast<uint8_t>(m_data[m_pos++]);
    return true;
  }

  bool u64(uint64_t &v)
  {
    uint32_t hi = 0;
    uint32_t lo = 0;
    if (!u32(hi) || !u32(lo))
      return false;
    v = (static_cast<uint64_t>(hi) << 32) | lo;
    return true;
  }

  bool bytes(uint64_t n, std::string &out)
  {
    if (remaining() < n)
      return false;
    out.assign(m_data, m_pos, static_cast<size_t>(n));
    m_pos += static_cast<size_t>(n);
    return true;
  }

  size_t remaining() const
  {
    return m_data.size() - m_pos;
  }

private:
  const std::string &m_data;
  size_t m_pos = 0;
};

// overhead of one entry besides its path and content
constexpr size_t kEntryOverhead = 1 + 4 + 8;

bool readFile(const fs::path &path, std::string &out)
{
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad();
}

bool addFile(
    const fs::path &path, const std::string &rel, std::vector<FileClipboard::Entry> &entries, size_t &total,
    size_t maxBytes
)
{
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec) {
    LOG_WARN("file clipboard: can't read size of %s: %s", FileClipboard::toUtf8(path).c_str(), ec.message().c_str());
    return false;
  }
  total += kEntryOverhead + rel.size() + size;
  if (total > maxBytes) {
    LOG_INFO("file clipboard: copied files are larger than the clipboard limit (%zu KB)", maxBytes / 1024);
    return false;
  }
  FileClipboard::Entry entry{FileClipboard::Kind::File, rel, {}};
  if (!readFile(path, entry.data)) {
    LOG_WARN("file clipboard: can't read %s", FileClipboard::toUtf8(path).c_str());
    return false;
  }
  entries.push_back(std::move(entry));
  return true;
}

bool addDirectory(
    const fs::path &root, const std::string &rootRel, std::vector<FileClipboard::Entry> &entries, size_t &total,
    size_t maxBytes
)
{
  total += kEntryOverhead + rootRel.size();
  entries.push_back({FileClipboard::Kind::Directory, rootRel, {}});

  std::error_code ec;
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
  if (ec) {
    LOG_WARN("file clipboard: can't list %s: %s", FileClipboard::toUtf8(root).c_str(), ec.message().c_str());
    return false;
  }

  for (const fs::recursive_directory_iterator end; it != end; it.increment(ec)) {
    if (ec) {
      LOG_WARN("file clipboard: can't list %s: %s", FileClipboard::toUtf8(root).c_str(), ec.message().c_str());
      return false;
    }
    const auto &item = *it;
    const auto relPart = item.path().lexically_relative(root).generic_u8string();
    const auto rel = rootRel + "/" + std::string(relPart.begin(), relPart.end());

    if (item.is_symlink(ec)) {
      LOG_DEBUG("file clipboard: skipping link %s", rel.c_str());
      it.disable_recursion_pending();
      continue;
    }
    if (item.is_directory(ec)) {
      total += kEntryOverhead + rel.size();
      entries.push_back({FileClipboard::Kind::Directory, rel, {}});
    } else if (item.is_regular_file(ec)) {
      if (!addFile(item.path(), rel, entries, total, maxBytes))
        return false;
    } else {
      LOG_DEBUG("file clipboard: skipping special file %s", rel.c_str());
    }
    if (total > maxBytes) {
      LOG_INFO("file clipboard: copied files are larger than the clipboard limit (%zu KB)", maxBytes / 1024);
      return false;
    }
  }
  return true;
}

// a name that is not taken yet in dir (if given) nor in taken: "name", "name (2)", "name (3)", ...
std::string uniqueName(const fs::path &dir, const std::string &name, std::vector<std::string> &taken)
{
  auto candidate = name;
  for (int n = 2;; ++n) {
    std::error_code ec;
    const bool used = std::find(taken.begin(), taken.end(), candidate) != taken.end() ||
                      (!dir.empty() && fs::exists(dir / FileClipboard::fromUtf8(candidate), ec));
    if (!used)
      break;
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0)
      candidate = name + " (" + std::to_string(n) + ")";
    else
      candidate = name.substr(0, dot) + " (" + std::to_string(n) + ")" + name.substr(dot);
  }
  taken.push_back(candidate);
  return candidate;
}

struct UnpackCache
{
  std::mutex mutex;
  QByteArray hash;
  std::vector<fs::path> paths;
};

UnpackCache &unpackCache()
{
  static UnpackCache cache;
  return cache;
}

} // namespace

fs::path FileClipboard::fromUtf8(const std::string &utf8)
{
  return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string FileClipboard::toUtf8(const fs::path &path)
{
  const auto u8 = path.u8string();
  return std::string(u8.begin(), u8.end());
}

bool FileClipboard::isSafeRelativePath(const std::string &path)
{
  if (path.empty() || path.front() == '/' || path.back() == '/')
    return false;
  if (path.find_first_of(std::string("\\:\0", 3)) != std::string::npos)
    return false;

  size_t start = 0;
  while (start <= path.size()) {
    const auto slash = path.find('/', start);
    const auto part = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    if (part.empty() || part == "." || part == "..")
      return false;
    if (slash == std::string::npos)
      break;
    start = slash + 1;
  }
  return true;
}

std::string FileClipboard::encode(const std::vector<Entry> &entries)
{
  std::string out;
  out.append(kMagic, sizeof(kMagic));
  writeU32(out, kVersion);
  writeU32(out, static_cast<uint32_t>(entries.size()));
  for (const auto &entry : entries) {
    out.push_back(static_cast<char>(entry.kind));
    writeU32(out, static_cast<uint32_t>(entry.path.size()));
    out.append(entry.path);
    writeU64(out, entry.data.size());
    out.append(entry.data);
  }
  return out;
}

std::optional<std::string> FileClipboard::pack(const std::vector<fs::path> &paths, size_t maxBytes)
{
  if (paths.empty())
    return std::nullopt;

  std::vector<Entry> entries;
  size_t total = sizeof(kMagic) + 8;
  std::vector<std::string> topNames;

  for (const auto &path : paths) {
    auto name = toUtf8(path.filename());
    if (name.empty()) // "C:\" or a path with a trailing separator
      name = toUtf8(path.parent_path().filename());
    if (name.empty() || !isSafeRelativePath(name)) {
      LOG_WARN("file clipboard: can't share %s", toUtf8(path).c_str());
      return std::nullopt;
    }
    // two copied items may share a name when they come from different folders
    name = uniqueName({}, name, topNames);

    std::error_code ec;
    if (fs::is_directory(path, ec)) {
      if (!addDirectory(path, name, entries, total, maxBytes))
        return std::nullopt;
    } else if (fs::is_regular_file(path, ec)) {
      if (!addFile(path, name, entries, total, maxBytes))
        return std::nullopt;
    } else {
      LOG_WARN("file clipboard: %s is not a file or folder", toUtf8(path).c_str());
      return std::nullopt;
    }
  }

  LOG_DEBUG("file clipboard: packed %zu entries, %zu bytes", entries.size(), total);
  return encode(entries);
}

std::optional<std::vector<FileClipboard::Entry>> FileClipboard::decode(const std::string &payload)
{
  Reader reader(payload);
  std::string magic;
  uint32_t version = 0;
  uint32_t count = 0;
  if (!reader.bytes(sizeof(kMagic), magic) || magic != std::string(kMagic, sizeof(kMagic)) || !reader.u32(version) ||
      version != kVersion || !reader.u32(count)) {
    LOG_WARN("file clipboard: unknown payload");
    return std::nullopt;
  }
  // each entry takes at least kEntryOverhead bytes, so a bogus count fails here
  if (count > reader.remaining() / kEntryOverhead) {
    LOG_WARN("file clipboard: truncated payload");
    return std::nullopt;
  }

  std::vector<Entry> entries;
  entries.reserve(count);
  std::vector<std::string> directories;
  for (uint32_t i = 0; i < count; ++i) {
    uint8_t kind = 0;
    uint32_t pathSize = 0;
    uint64_t dataSize = 0;
    Entry entry;
    if (!reader.u8(kind) || !reader.u32(pathSize) || !reader.bytes(pathSize, entry.path) || !reader.u64(dataSize) ||
        !reader.bytes(dataSize, entry.data)) {
      LOG_WARN("file clipboard: truncated payload");
      return std::nullopt;
    }
    if (kind > static_cast<uint8_t>(Kind::Directory) || !isSafeRelativePath(entry.path)) {
      LOG_WARN("file clipboard: rejecting unsafe entry");
      return std::nullopt;
    }
    entry.kind = static_cast<Kind>(kind);
    if (entry.kind == Kind::Directory && dataSize != 0) {
      LOG_WARN("file clipboard: rejecting folder with content");
      return std::nullopt;
    }
    const auto slash = entry.path.find_last_of('/');
    if (slash != std::string::npos) {
      const auto parent = entry.path.substr(0, slash);
      if (std::find(directories.begin(), directories.end(), parent) == directories.end()) {
        LOG_WARN("file clipboard: rejecting entry outside a listed folder");
        return std::nullopt;
      }
    }
    if (entry.kind == Kind::Directory)
      directories.push_back(entry.path);
    entries.push_back(std::move(entry));
  }
  if (reader.remaining() != 0) {
    LOG_WARN("file clipboard: trailing bytes in payload");
    return std::nullopt;
  }
  return entries;
}

fs::path FileClipboard::defaultReceiveRoot()
{
  auto base = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
  if (base.isEmpty())
    base = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
  return fs::path(base.toStdU16String()) / "Deskflow Clipboard";
}

std::vector<fs::path> FileClipboard::unpack(const std::string &payload)
{
  return unpack(payload, defaultReceiveRoot());
}

std::vector<fs::path> FileClipboard::unpack(const std::string &payload, const fs::path &receiveRoot)
{
  const auto hash = QCryptographicHash::hash(
      QByteArrayView(payload.data(), static_cast<qsizetype>(payload.size())), QCryptographicHash::Sha256
  );

  auto &cache = unpackCache();
  std::scoped_lock lock{cache.mutex};
  if (cache.hash == hash) {
    std::error_code ec;
    const bool allThere =
        std::all_of(cache.paths.begin(), cache.paths.end(), [&ec](const fs::path &p) { return fs::exists(p, ec); });
    if (allThere && !cache.paths.empty())
      return cache.paths;
  }

  const auto entries = decode(payload);
  if (!entries)
    return {};

  // one folder per paste keeps items with the same name apart
  const auto stamp = QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss").toStdString();
  std::vector<std::string> taken;
  const auto dest = receiveRoot / fromUtf8(uniqueName(receiveRoot, stamp, taken));

  std::error_code ec;
  fs::create_directories(dest, ec);
  if (ec) {
    LOG_ERR("file clipboard: can't create %s: %s", toUtf8(dest).c_str(), ec.message().c_str());
    return {};
  }

  std::vector<fs::path> topLevel;
  for (const auto &entry : *entries) {
    const auto target = dest / fromUtf8(entry.path);
    if (entry.kind == Kind::Directory) {
      fs::create_directories(target, ec);
      if (ec) {
        LOG_ERR("file clipboard: can't create %s: %s", toUtf8(target).c_str(), ec.message().c_str());
        return {};
      }
    } else {
      std::ofstream out(target, std::ios::binary | std::ios::trunc);
      out.write(entry.data.data(), static_cast<std::streamsize>(entry.data.size()));
      if (!out) {
        LOG_ERR("file clipboard: can't write %s", toUtf8(target).c_str());
        return {};
      }
    }
    if (entry.path.find('/') == std::string::npos)
      topLevel.push_back(target);
  }

  LOG_INFO("file clipboard: received %zu item(s) in %s", topLevel.size(), toUtf8(dest).c_str());
  cache.hash = hash;
  cache.paths = topLevel;
  return topLevel;
}

} // namespace deskflow
