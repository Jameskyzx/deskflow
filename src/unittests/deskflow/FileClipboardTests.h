/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/Log.h"

#include <QTemporaryDir>
#include <QTest>

class FileClipboardTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase();
  void packAndUnpackFiles();
  void packAndUnpackFolder();
  void sameNamesStayApart();
  void unpackSamePayloadOnce();
  void packRespectsLimit();
  void rejectsUnsafePaths();
  void rejectsTruncatedPayload();
  void clipboardCarriesFiles();
  void oldPeerSkipsFiles();

private:
  Log m_log;
};
