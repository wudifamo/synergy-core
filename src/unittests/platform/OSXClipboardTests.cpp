/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <sithlord48@gmail.com>
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Synergy App Ltd
 * SPDX-FileCopyrightText: (C) 2011 Nick Bolton
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXClipboardTests.h"

#include "platform/OSXClipboard.h"
#include "platform/OSXClipboardUTF8Converter.h"

#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QUrl>

void OSXClipboardTests::open()
{
  OSXClipboard clipboard;
  QVERIFY(clipboard.open(0));
  QVERIFY(clipboard.empty());
  clipboard.close();
}

void OSXClipboardTests::singleFormat()
{
  using enum IClipboard::Format;

  OSXClipboard clipboard;
  QVERIFY(clipboard.empty());
  clipboard.add(Text, m_testString);
  QVERIFY(clipboard.has(Text));
  QCOMPARE(clipboard.get(Text), m_testString);
}

void OSXClipboardTests::formatConvert_UTF8()
{
  OSXClipboardUTF8Converter converter;
  QCOMPARE(IClipboard::Format::Text, converter.getFormat());
  QCOMPARE(converter.getOSXFormat(), CFSTR("public.utf8-plain-text"));
  QCOMPARE(converter.fromIClipboard("test data\n"), "test data\r");
  QCOMPARE(converter.toIClipboard("test data\r"), "test data\n");
}

void OSXClipboardTests::fileReference()
{
  QTemporaryFile file(QDir::temp().filePath(QStringLiteral("deskflow test-XXXXXX.txt")));
  QVERIFY(file.open());
  const auto path = QFileInfo(file.fileName()).canonicalFilePath();
  QVERIFY(!path.isEmpty());

  const auto pathUrl = QUrl::fromLocalFile(path).toCFURL();
  QVERIFY(pathUrl != nullptr);
  const auto referenceUrl = CFURLCreateFileReferenceURL(kCFAllocatorDefault, pathUrl, nullptr);
  CFRelease(pathUrl);
  QVERIFY(referenceUrl != nullptr);
  const auto encodedUrl = QString::fromCFString(CFURLGetString(referenceUrl)).toUtf8();
  CFRelease(referenceUrl);
  QVERIFY(QUrl::fromEncoded(encodedUrl).toLocalFile() != path);

  OSXClipboard clipboard;
  PasteboardRef pasteboard = nullptr;
  QCOMPARE(PasteboardCreate(kPasteboardClipboard, &pasteboard), noErr);
  const auto releasePasteboard = qScopeGuard([pasteboard] { CFRelease(pasteboard); });
  PasteboardSynchronize(pasteboard);
  QCOMPARE(PasteboardClear(pasteboard), noErr);

  const auto data =
      CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(encodedUrl.constData()), encodedUrl.size());
  QVERIFY(data != nullptr);
  const auto status = PasteboardPutItemFlavor(
      pasteboard, reinterpret_cast<PasteboardItemID>(1), CFSTR("public.file-url"), data, kPasteboardFlavorNoFlags
  );
  CFRelease(data);
  QCOMPARE(status, noErr);

  clipboard.synchronize();
  QCOMPARE(clipboard.get(IClipboard::Format::LocalFile), path.toStdString());
}

QTEST_MAIN(OSXClipboardTests)
