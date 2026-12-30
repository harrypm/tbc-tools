/************************************************************************

    testmetadataconverterutil.cpp

    Sanity tests for metadata converter utility helpers.

************************************************************************/

// The checks below are assert()s: keep them in Release builds (-DNDEBUG),
// where they would otherwise compile to nothing and the test always pass.
#undef NDEBUG

#include <QCoreApplication>
#include <QDir>
#include <QtGlobal>

#include <cassert>

#include "metadataconverterutil.h"

namespace {
void testDirectionInference()
{
    using MetadataConverterUtil::MetadataConversionDirection;

    assert(MetadataConverterUtil::inferMetadataConversionDirection(QStringLiteral("captures/input.json"))
           == MetadataConversionDirection::JsonToSqlite);
    assert(MetadataConverterUtil::inferMetadataConversionDirection(QStringLiteral("captures/input.db"))
           == MetadataConversionDirection::SqliteToJson);
    assert(MetadataConverterUtil::inferMetadataConversionDirection(QStringLiteral("captures\\input.json"))
           == MetadataConversionDirection::JsonToSqlite);
    assert(MetadataConverterUtil::inferMetadataConversionDirection(QStringLiteral("captures\\input.db"))
           == MetadataConversionDirection::SqliteToJson);
    assert(MetadataConverterUtil::inferMetadataConversionDirection(QStringLiteral("captures/input.txt"))
           == MetadataConversionDirection::Unknown);
}

void assertNativeSeparatorsOnly(const QString &path)
{
    const QChar nativeSeparator = QDir::separator();
    const QChar alternateSeparator = (nativeSeparator == QLatin1Char('/')) ? QLatin1Char('\\') : QLatin1Char('/');
    assert(!path.contains(alternateSeparator));
}

void testOutputPathFormatting()
{
    using MetadataConverterUtil::MetadataConversionDirection;

    const QString outputFromForwardSlashes = MetadataConverterUtil::defaultMetadataOutputPath(
        QStringLiteral("captures/input.json"),
        MetadataConversionDirection::JsonToSqlite);
    assert(outputFromForwardSlashes.endsWith(QStringLiteral(".db")));
    assertNativeSeparatorsOnly(outputFromForwardSlashes);

    const QString outputFromBackslashes = MetadataConverterUtil::defaultMetadataOutputPath(
        QStringLiteral("captures\\input.db"),
        MetadataConversionDirection::SqliteToJson);
    assert(outputFromBackslashes.endsWith(QStringLiteral(".json")));
    assertNativeSeparatorsOnly(outputFromBackslashes);

    const QString unknownDirectionOutput = MetadataConverterUtil::defaultMetadataOutputPath(
        QStringLiteral("captures/input.unknown"),
        MetadataConversionDirection::Unknown);
    assert(unknownDirectionOutput.isEmpty());

    // A file at a drive or file-system root ("U:/", "/") must not get a
    // doubled separator ("U:\\input.json")
    const QString rootOutput = MetadataConverterUtil::defaultMetadataOutputPath(
        QDir::rootPath() + QStringLiteral("input.db"),
        MetadataConversionDirection::SqliteToJson);
    assert(rootOutput == QDir::toNativeSeparators(QDir::rootPath() + QStringLiteral("input.json")));
}

void testPathNormalization()
{
    const QString normalizedMixed = MetadataConverterUtil::normalizePathForCurrentPlatform(
        QStringLiteral("captures\\nested/path\\input.json"));
    assertNativeSeparatorsOnly(normalizedMixed);
    assert(normalizedMixed.endsWith(QStringLiteral("input.json")));
}
} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testDirectionInference();
    testOutputPathFormatting();
    testPathNormalization();

    return 0;
}
