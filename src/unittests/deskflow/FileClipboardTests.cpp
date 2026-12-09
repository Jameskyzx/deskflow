/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "FileClipboardTests.h"

#include "deskflow/Clipboard.h"
#include "deskflow/FileClipboard.h"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using deskflow::FileClipboard;

namespace {

fs::path dirPath(const QTemporaryDir &dir)
{
  return FileClipboard::fromUtf8(dir.path().toStdString());
}

void writeFile(const fs::path &path, const std::string &data)
{
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  out << data;
}

std::string readFile(const fs::path &path)
{
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string binaryData()
{
  std::string data;
  for (int i = 0; i < 70000; ++i)
    data.push_back(static_cast<char>(i * 31));
  return data;
}

} // namespace

void FileClipboardTests::initTestCase()
{
  m_log.setFilter(LogLevel::Level::Verbose);
}

void FileClipboardTests::packAndUnpackFiles()
{
  QTemporaryDir src;
  QTemporaryDir dst;
  const auto a = dirPath(src) / "notes.txt";
  const auto b = dirPath(src) / FileClipboard::fromUtf8("截图 1.bin");
  writeFile(a, "hello");
  writeFile(b, binaryData());

  const auto payload = FileClipboard::pack({a, b}, 1024 * 1024);
  QVERIFY(payload.has_value());

  const auto out = FileClipboard::unpack(*payload, dirPath(dst));
  QCOMPARE(out.size(), size_t{2});
  QCOMPARE(FileClipboard::toUtf8(out[0].filename()), std::string("notes.txt"));
  QCOMPARE(FileClipboard::toUtf8(out[1].filename()), std::string("截图 1.bin"));
  QCOMPARE(readFile(out[0]), std::string("hello"));
  QCOMPARE(readFile(out[1]), binaryData());
  QCOMPARE(out[0].parent_path().parent_path(), dirPath(dst));
}

void FileClipboardTests::packAndUnpackFolder()
{
  QTemporaryDir src;
  QTemporaryDir dst;
  const auto root = dirPath(src) / "project";
  writeFile(root / "a.txt", "A");
  writeFile(root / "sub" / "b.txt", "B");
  fs::create_directories(root / "empty");

  const auto payload = FileClipboard::pack({root}, 1024 * 1024);
  QVERIFY(payload.has_value());

  const auto out = FileClipboard::unpack(*payload, dirPath(dst));
  QCOMPARE(out.size(), size_t{1});
  QVERIFY(fs::is_directory(out[0]));
  QCOMPARE(readFile(out[0] / "a.txt"), std::string("A"));
  QCOMPARE(readFile(out[0] / "sub" / "b.txt"), std::string("B"));
  QVERIFY(fs::is_directory(out[0] / "empty"));
}

void FileClipboardTests::sameNamesStayApart()
{
  QTemporaryDir src;
  QTemporaryDir dst;
  const auto a = dirPath(src) / "one" / "report.txt";
  const auto b = dirPath(src) / "two" / "report.txt";
  writeFile(a, "1");
  writeFile(b, "2");

  const auto payload = FileClipboard::pack({a, b}, 1024);
  QVERIFY(payload.has_value());
  const auto out = FileClipboard::unpack(*payload, dirPath(dst));
  QCOMPARE(out.size(), size_t{2});
  QCOMPARE(FileClipboard::toUtf8(out[1].filename()), std::string("report (2).txt"));
  QCOMPARE(readFile(out[1]), std::string("2"));
}

void FileClipboardTests::unpackSamePayloadOnce()
{
  QTemporaryDir dst;
  const auto payload = FileClipboard::encode({{FileClipboard::Kind::File, "once.txt", "x"}});

  const auto first = FileClipboard::unpack(payload, dirPath(dst));
  const auto second = FileClipboard::unpack(payload, dirPath(dst));
  QCOMPARE(first.size(), size_t{1});
  QCOMPARE(second, first);

  // unpacked again once the user removed the earlier copy
  fs::remove_all(first[0]);
  const auto third = FileClipboard::unpack(payload, dirPath(dst));
  QCOMPARE(third.size(), size_t{1});
  QVERIFY(fs::exists(third[0]));
}

void FileClipboardTests::packRespectsLimit()
{
  QTemporaryDir src;
  const auto a = dirPath(src) / "big.bin";
  writeFile(a, binaryData());
  QVERIFY(!FileClipboard::pack({a}, 1024).has_value());
  QVERIFY(!FileClipboard::pack({dirPath(src) / "missing"}, 1024).has_value());
  QVERIFY(!FileClipboard::pack({}, 1024).has_value());
}

void FileClipboardTests::rejectsUnsafePaths()
{
  QVERIFY(FileClipboard::isSafeRelativePath("a/b c.txt"));
  for (const auto *bad : {"", "/etc/passwd", "../x", "a/../../x", "a/./b", "a//b", "a/", "C:/x", "a\\b", ".."}) {
    QVERIFY2(!FileClipboard::isSafeRelativePath(bad), bad);
    const auto payload = FileClipboard::encode({{FileClipboard::Kind::File, bad, "x"}});
    QVERIFY(!FileClipboard::decode(payload).has_value());
  }

  // a nested entry must sit in a folder listed before it
  const auto orphan = FileClipboard::encode({{FileClipboard::Kind::File, "dir/x", "x"}});
  QVERIFY(!FileClipboard::decode(orphan).has_value());

  QTemporaryDir dst;
  const auto escape = FileClipboard::encode({{FileClipboard::Kind::File, "../escape.txt", "x"}});
  QVERIFY(FileClipboard::unpack(escape, dirPath(dst)).empty());
  QVERIFY(!fs::exists(dirPath(dst).parent_path() / "escape.txt"));
}

void FileClipboardTests::rejectsTruncatedPayload()
{
  const auto payload = FileClipboard::encode({{FileClipboard::Kind::File, "a.txt", "hello"}});
  for (size_t n = 0; n < payload.size(); ++n)
    QVERIFY(!FileClipboard::decode(payload.substr(0, n)).has_value());
  QVERIFY(!FileClipboard::decode(payload + "x").has_value());
  QVERIFY(FileClipboard::decode(payload).has_value());

  // a huge entry count can't make the decoder allocate
  std::string bogus = payload.substr(0, 8) + std::string("\xff\xff\xff\xff", 4);
  QVERIFY(!FileClipboard::decode(bogus).has_value());
}

void FileClipboardTests::clipboardCarriesFiles()
{
  const auto payload = FileClipboard::encode({{FileClipboard::Kind::File, "a.txt", "hello"}});
  Clipboard source;
  source.open(0);
  source.empty();
  source.add(IClipboard::Format::Text, "a.txt");
  source.add(IClipboard::Format::Files, payload);
  source.close();

  Clipboard target;
  target.unmarshall(source.marshall(), 0);
  target.open(0);
  QVERIFY(target.has(IClipboard::Format::Files));
  QCOMPARE(target.get(IClipboard::Format::Files), payload);
  QCOMPARE(target.get(IClipboard::Format::Text), std::string("a.txt"));
  target.close();
}

void FileClipboardTests::oldPeerSkipsFiles()
{
  // what a peer with only Text/HTML/Bitmap sends: text, then a format id it
  // doesn't know (99) -- the receiver must keep the text and skip the rest
  std::string data;
  auto u32 = [&data](uint32_t v) {
    for (int s = 24; s >= 0; s -= 8)
      data.push_back(static_cast<char>((v >> s) & 0xff));
  };
  u32(2);
  u32(0);
  u32(2);
  data += "hi";
  u32(99);
  u32(3);
  data += "xyz";

  Clipboard target;
  target.unmarshall(data, 0);
  target.open(0);
  QCOMPARE(target.get(IClipboard::Format::Text), std::string("hi"));
  QVERIFY(!target.has(IClipboard::Format::Files));
  target.close();
}

QTEST_MAIN(FileClipboardTests)
