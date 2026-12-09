/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "platform/MSWindowsClipboard.h"

//! Convert files copied in Explorer (CF_HDROP) to/from IClipboard::Format::Files
/*!
Reading packs the copied files with their contents. Writing unpacks the
received files into <Downloads>/Deskflow Clipboard and puts that copy on
the clipboard, so a paste in Explorer copies it where the user wants.
*/
class MSWindowsClipboardFilesConverter : public IMSWindowsClipboardConverter
{
public:
  MSWindowsClipboardFilesConverter() = default;
  ~MSWindowsClipboardFilesConverter() override = default;

  // IMSWindowsClipboardConverter overrides
  IClipboard::Format getFormat() const override;
  UINT getWin32Format() const override;
  HANDLE fromIClipboard(const std::string &) const override;
  std::string toIClipboard(HANDLE) const override;
};
