/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Synergy App Ltd
 * SPDX-FileCopyrightText: (C) 2004 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/OSXClipboard.h"

#include "arch/ArchException.h"
#include "base/Log.h"
#include "deskflow/FileClipboard.h"
#include "platform/OSXClipboardBMPConverter.h"
#include "platform/OSXClipboardHTMLConverter.h"
#include "platform/OSXClipboardTextConverter.h"
#include "platform/OSXClipboardUTF16Converter.h"
#include "platform/OSXClipboardUTF8Converter.h"

#include <climits>

using deskflow::FileClipboard;

namespace {
const CFStringRef kFileUrlFlavor = CFSTR("public.file-url");
}

//
// OSXClipboard
//

OSXClipboard::OSXClipboard() : m_time(0), m_pboard(nullptr)
{
  m_converters.push_back(new OSXClipboardHTMLConverter);
  m_converters.push_back(new OSXClipboardBMPConverter);
  m_converters.push_back(new OSXClipboardUTF8Converter);
  m_converters.push_back(new OSXClipboardUTF16Converter);
  m_converters.push_back(new OSXClipboardTextConverter);

  OSStatus createErr = PasteboardCreate(kPasteboardClipboard, &m_pboard);
  if (createErr != noErr) {
    LOG_WARN("failed to create clipboard reference: error %i", createErr);
    LOG_ERR("unable to connect to pasteboard, clipboard sharing disabled", createErr);
    m_pboard = nullptr;
    return;
  }

  OSStatus syncErr = PasteboardSynchronize(m_pboard);
  if (syncErr != noErr) {
    LOG_WARN("failed to syncronize clipboard: error %i", syncErr);
  }
}

OSXClipboard::~OSXClipboard()
{
  clearConverters();
}

bool OSXClipboard::empty()
{
  LOG_DEBUG("emptying clipboard");
  if (m_pboard == nullptr)
    return false;

  OSStatus err = PasteboardClear(m_pboard);
  if (err != noErr) {
    LOG_WARN("failed to clear clipboard: error %i", err);
    return false;
  }

  return true;
}

bool OSXClipboard::synchronize()
{
  if (m_pboard == nullptr)
    return false;

  PasteboardSyncFlags flags = PasteboardSynchronize(m_pboard);
  LOG_VERBOSE("flags: %x", flags);

  if (flags & kPasteboardModified) {
    return true;
  }
  return false;
}

void OSXClipboard::add(Format format, const std::string &data)
{
  if (m_pboard == nullptr)
    return;

  LOG_DEBUG("add %d bytes to clipboard format: %d", data.size(), format);
  if (format == IClipboard::Format::Text) {
    LOG_DEBUG("format of data to be added to clipboard was kText");
  } else if (format == IClipboard::Format::Bitmap) {
    LOG_DEBUG("format of data to be added to clipboard was kBitmap");
  } else if (format == IClipboard::Format::HTML) {
    LOG_DEBUG("format of data to be added to clipboard was kHTML");
  } else if (format == IClipboard::Format::Files) {
    LOG_DEBUG("format of data to be added to clipboard was kFiles");
    addFiles(data);
    return;
  }

  for (ConverterList::const_iterator index = m_converters.begin(); index != m_converters.end(); ++index) {

    IOSXClipboardConverter *converter = *index;

    // skip converters for other formats
    if (converter->getFormat() == format) {
      std::string osXData = converter->fromIClipboard(data);
      CFStringRef flavorType = converter->getOSXFormat();
      CFDataRef dataRef = CFDataCreate(kCFAllocatorDefault, (uint8_t *)osXData.data(), osXData.size());
      PasteboardItemID itemID = 0;

      if (dataRef) {
        PasteboardPutItemFlavor(m_pboard, itemID, flavorType, dataRef, kPasteboardFlavorNoFlags);

        CFRelease(dataRef);
        LOG_DEBUG("added %d bytes to clipboard format: %d", data.size(), format);
      }
    }
  }
}

bool OSXClipboard::open(Time time) const
{
  if (m_pboard == nullptr)
    return false;

  LOG_DEBUG("opening clipboard");
  m_time = time;
  return true;
}

void OSXClipboard::close() const
{
  LOG_DEBUG("closing clipboard");
  /* not needed */
}

IClipboard::Time OSXClipboard::getTime() const
{
  return m_time;
}

bool OSXClipboard::has(Format format) const
{
  if (m_pboard == nullptr)
    return false;

  if (format == IClipboard::Format::Files) {
    ItemCount count = 0;
    PasteboardGetItemCount(m_pboard, &count);
    for (ItemCount i = 1; i <= count; ++i) {
      PasteboardItemID item;
      PasteboardFlavorFlags flags;
      if (PasteboardGetItemIdentifier(m_pboard, static_cast<CFIndex>(i), &item) == noErr &&
          PasteboardGetItemFlavorFlags(m_pboard, item, kFileUrlFlavor, &flags) == noErr) {
        return true;
      }
    }
    return false;
  }

  PasteboardItemID item;
  PasteboardGetItemIdentifier(m_pboard, (CFIndex)1, &item);

  for (ConverterList::const_iterator index = m_converters.begin(); index != m_converters.end(); ++index) {
    IOSXClipboardConverter *converter = *index;
    if (converter->getFormat() == format) {
      PasteboardFlavorFlags flags;
      CFStringRef type = converter->getOSXFormat();

      OSStatus res;

      if ((res = PasteboardGetItemFlavorFlags(m_pboard, item, type, &flags)) == noErr) {
        return true;
      }
    }
  }

  return false;
}

std::string OSXClipboard::get(Format format) const
{
  CFStringRef type;
  PasteboardItemID item;
  std::string result;

  if (m_pboard == nullptr)
    return result;

  if (format == IClipboard::Format::Files) {
    const auto files = copiedFiles();
    if (files.empty())
      return result;
    if (auto packed = FileClipboard::pack(files, FileClipboard::kMaxPackBytes))
      result = std::move(*packed);
    return result;
  }

  PasteboardGetItemIdentifier(m_pboard, (CFIndex)1, &item);

  // find the converter for the first clipboard format we can handle
  IOSXClipboardConverter *converter = nullptr;
  for (ConverterList::const_iterator index = m_converters.begin(); index != m_converters.end(); ++index) {
    converter = *index;

    PasteboardFlavorFlags flags;
    type = converter->getOSXFormat();

    if (converter->getFormat() == format && PasteboardGetItemFlavorFlags(m_pboard, item, type, &flags) == noErr) {
      break;
    }
    converter = nullptr;
  }

  // if no converter then we don't recognize any formats
  if (converter == nullptr) {
    LOG_DEBUG("unable to find converter for data");
    return result;
  }

  // get the clipboard data.
  CFDataRef buffer = nullptr;
  try {
    OSStatus err = PasteboardCopyItemFlavorData(m_pboard, item, type, &buffer);

    if (err != noErr) {
      throw err;
    }

    result = std::string((char *)CFDataGetBytePtr(buffer), CFDataGetLength(buffer));
  } catch (OSStatus err) {
    LOG_DEBUG("exception thrown in OSXClipboard::get MacError (%d)", err);
  } catch (...) {
    LOG_DEBUG("unknown exception in OSXClipboard::get");
    RETHROW_THREADEXCEPTION
  }

  if (buffer != nullptr)
    CFRelease(buffer);

  return converter->toIClipboard(result);
}

std::vector<std::filesystem::path> OSXClipboard::copiedFiles() const
{
  std::vector<std::filesystem::path> files;
  ItemCount count = 0;
  if (PasteboardGetItemCount(m_pboard, &count) != noErr)
    return files;

  for (ItemCount i = 1; i <= count; ++i) {
    PasteboardItemID item;
    CFDataRef data = nullptr;
    if (PasteboardGetItemIdentifier(m_pboard, static_cast<CFIndex>(i), &item) != noErr ||
        PasteboardCopyItemFlavorData(m_pboard, item, kFileUrlFlavor, &data) != noErr || data == nullptr) {
      continue;
    }

    // Finder publishes file reference URLs (file:///.file/id=...), resolve them to a path
    CFURLRef url = CFURLCreateWithBytes(
        kCFAllocatorDefault, CFDataGetBytePtr(data), CFDataGetLength(data), kCFStringEncodingUTF8, nullptr
    );
    CFRelease(data);
    if (url == nullptr)
      continue;
    CFURLRef pathUrl = CFURLCreateFilePathURL(kCFAllocatorDefault, url, nullptr);
    CFRelease(url);
    if (pathUrl == nullptr)
      continue;

    char path[PATH_MAX * 4];
    if (CFURLGetFileSystemRepresentation(pathUrl, true, reinterpret_cast<UInt8 *>(path), sizeof(path))) {
      files.emplace_back(FileClipboard::fromUtf8(path));
    }
    CFRelease(pathUrl);
  }

  LOG_DEBUG("found %zu copied file(s) on the pasteboard", files.size());
  return files;
}

void OSXClipboard::addFiles(const std::string &data)
{
  const auto paths = FileClipboard::unpack(data);

  // the first file shares item 0 with the text, like a copy in Finder does
  uintptr_t itemIndex = 0;
  for (const auto &path : paths) {
    const auto utf8 = FileClipboard::toUtf8(path);
    std::error_code ec;
    const bool isDirectory = std::filesystem::is_directory(path, ec);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(utf8.data()), static_cast<CFIndex>(utf8.size()),
        isDirectory
    );
    if (url == nullptr)
      continue;
    CFDataRef urlData = CFURLCreateData(kCFAllocatorDefault, url, kCFStringEncodingUTF8, true);
    CFRelease(url);
    if (urlData == nullptr)
      continue;

    auto itemID = reinterpret_cast<PasteboardItemID>(itemIndex++);
    const OSStatus err = PasteboardPutItemFlavor(m_pboard, itemID, kFileUrlFlavor, urlData, kPasteboardFlavorNoFlags);
    CFRelease(urlData);
    if (err != noErr) {
      LOG_WARN("failed to put received file on the clipboard: error %i", err);
    }
  }
  LOG_DEBUG("put %zu received file(s) on the clipboard", paths.size());
}

void OSXClipboard::clearConverters()
{
  if (m_pboard == nullptr)
    return;

  for (ConverterList::iterator index = m_converters.begin(); index != m_converters.end(); ++index) {
    delete *index;
  }
  m_converters.clear();
}
