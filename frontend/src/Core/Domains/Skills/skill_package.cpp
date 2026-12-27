#include "skill_package.h"

#include "Core/Domains/Studio/studio_yaml.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>

namespace SkillPackage
{
namespace
{
constexpr qint64 maximumSkillMdBytes = 256 * 1024;
constexpr qint64 maximumFileBytes = 2 * 1024 * 1024;
constexpr qint64 maximumPackageBytes = 16 * 1024 * 1024;
constexpr int maximumFiles = 200;

QString readAll(const QString &path, qint64 maxBytes, bool *ok)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxBytes) {
        *ok = false;
        return {};
    }
    *ok = true;
    return QString::fromUtf8(file.readAll());
}

bool isResource(const QString &path)
{
    return path.startsWith(QStringLiteral(":/"));
}
}

bool validName(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*$"));
    return !name.isEmpty() && name.size() <= 64 && pattern.match(name).hasMatch();
}

QVariantMap Package::toMap() const
{
    QVariantList fileList;
    for (const File &file : files) {
        fileList.append(QVariantMap{{QStringLiteral("path"), file.path}, {QStringLiteral("bytes"), file.bytes}});
    }
    return {
        {QStringLiteral("name"), name},
        {QStringLiteral("description"), description},
        {QStringLiteral("source"), source},
        {QStringLiteral("trusted"), trusted()},
        {QStringLiteral("version"), version()},
        {QStringLiteral("hash"), hash},
        {QStringLiteral("license"), license},
        {QStringLiteral("compatibility"), compatibility},
        {QStringLiteral("metadata"), metadata},
        {QStringLiteral("allowedTools"), allowedTools},
        {QStringLiteral("files"), fileList},
        {QStringLiteral("directory"), directory},
        {QStringLiteral("problems"), problems},
        {QStringLiteral("warnings"), warnings},
        {QStringLiteral("bodyLines"), body.count(QLatin1Char('\n')) + (body.isEmpty() ? 0 : 1)},
    };
}

bool parseSkillMd(const QString &raw, QVariantMap *frontMatter, QString *body, QString *error)
{
    QString text = raw;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    if (text.startsWith(QChar(0xFEFF))) {
        text.remove(0, 1);
    }
    if (!text.startsWith(QStringLiteral("---\n"))) {
        *error = QStringLiteral("SKILL.md must start with front matter between --- lines.");
        return false;
    }
    const qsizetype end = text.indexOf(QStringLiteral("\n---"), 3);
    if (end < 0) {
        *error = QStringLiteral("SKILL.md's front matter has no closing --- line.");
        return false;
    }
    const QString yaml = text.mid(4, end - 4 + 1);
    qsizetype bodyStart = text.indexOf(QLatin1Char('\n'), end + 4);
    *body = bodyStart < 0 ? QString() : text.mid(bodyStart + 1).trimmed();
    StudioYaml::Error yamlError;
    const auto parsed = StudioYaml::parse(yaml, &yamlError);
    if (!parsed || (parsed->isValid() && parsed->typeId() != QMetaType::QVariantMap)) {
        *error = parsed ? QStringLiteral("SKILL.md's front matter must be a map of fields.")
                        : QStringLiteral("SKILL.md front matter, line %1: %2").arg(yamlError.line + 1).arg(yamlError.message);
        return false;
    }
    *frontMatter = parsed->toMap();
    return true;
}

Package load(const QString &directory, const QString &source)
{
    Package package;
    package.source = source;
    package.directory = isResource(directory) ? directory : QFileInfo(directory).absoluteFilePath();
    const QString folderName = QFileInfo(directory).fileName();

    // Someone else's package holds its own files only: a linked folder or
    // SKILL.md could show another Library's or the home folder's text.
    if (source != builtIn && source != user) {
        const QFileInfo folder(directory);
        const QFileInfo instructions(QDir(directory).filePath(QStringLiteral("SKILL.md")));
        if (folder.isSymLink() || folder.isJunction() || folder.isShortcut() || instructions.isSymLink() || instructions.isShortcut()) {
            package.name = folderName;
            package.problems.append(QStringLiteral("The skill's folder or SKILL.md is a link; a skill may only hold its own files."));
            return package;
        }
    }

    bool ok = false;
    const QString skillMd = readAll(QDir(directory).filePath(QStringLiteral("SKILL.md")), maximumSkillMdBytes, &ok);
    if (!ok) {
        package.name = folderName;
        package.problems.append(QStringLiteral("There's no readable SKILL.md under 256 KB."));
        return package;
    }
    QVariantMap front;
    QString error;
    if (!parseSkillMd(skillMd, &front, &package.body, &error)) {
        package.name = folderName;
        package.problems.append(error);
        return package;
    }

    package.name = front.value(QStringLiteral("name")).toString().trimmed();
    package.description = front.value(QStringLiteral("description")).toString().trimmed();
    package.license = front.value(QStringLiteral("license")).toString().trimmed();
    package.compatibility = front.value(QStringLiteral("compatibility")).toString().trimmed();
    if (!validName(package.name)) {
        package.problems.append(QStringLiteral("name must be 1-64 lowercase letters, digits and single hyphens, not starting or ending with one."));
    } else if (package.name != folderName) {
        package.problems.append(QStringLiteral("name \"%1\" must match its folder \"%2\".").arg(package.name, folderName));
    }
    if (package.description.isEmpty() || package.description.size() > 1024) {
        package.problems.append(QStringLiteral("description must be 1-1024 characters: what the skill does and when to use it."));
    }
    if (package.compatibility.size() > 500) {
        package.problems.append(QStringLiteral("compatibility is at most 500 characters."));
    }
    const QVariant metadata = front.value(QStringLiteral("metadata"));
    if (metadata.isValid() && !metadata.isNull()) {
        if (metadata.typeId() != QMetaType::QVariantMap) {
            package.problems.append(QStringLiteral("metadata must be a map of text values."));
        } else {
            const QVariantMap map = metadata.toMap();
            for (auto it = map.begin(); it != map.end(); ++it) {
                if (it.value().typeId() == QMetaType::QVariantMap || it.value().typeId() == QMetaType::QVariantList) {
                    package.problems.append(QStringLiteral("metadata.%1 must be text.").arg(it.key()));
                } else {
                    package.metadata.insert(it.key(), it.value().toString());
                }
            }
        }
    }
    const QVariant tools = front.value(QStringLiteral("allowed-tools"));
    if (tools.typeId() == QMetaType::QString) {
        package.allowedTools = tools.toString().split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
    } else if (tools.typeId() == QMetaType::QVariantList) {
        for (const QVariant &tool : tools.toList()) {
            package.allowedTools.append(tool.toString());
        }
    }
    static const QStringList known{QStringLiteral("name"), QStringLiteral("description"), QStringLiteral("license"), QStringLiteral("compatibility"),
                                   QStringLiteral("metadata"), QStringLiteral("allowed-tools")};
    for (const QString &key : front.keys()) {
        if (!known.contains(key)) {
            package.warnings.append(QStringLiteral("Unknown front matter field \"%1\" is ignored (put extensions under metadata).").arg(key));
        }
    }
    const int lines = int(package.body.count(QLatin1Char('\n'))) + 1;
    if (lines > 500 || package.body.size() > 20000) {
        package.warnings.append(QStringLiteral("The instructions are long (%1 lines): move detail into references/ so it loads only when needed.").arg(lines));
    }

    // Every other file: inside the folder, no links, under the caps.
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayLiteral("SKILL.md\0"));
    hash.addData(skillMd.toUtf8());
    qint64 total = skillMd.toUtf8().size();
    QList<File> files;
    QDirIterator it(directory, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot | QDir::System, QDirIterator::Subdirectories);
    const QString root = package.directory;
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo info(path);
        QString relative = isResource(root) ? path.mid(root.size() + 1) : QDir(root).relativeFilePath(info.absoluteFilePath());
        relative = QDir::fromNativeSeparators(relative);
        if (relative == QStringLiteral("SKILL.md") || relative == QStringLiteral(".archivist-skill.json")) {
            continue;
        }
        // Symbolic links, and on Windows shortcuts (.lnk) and junctions.
        if (info.isSymLink() || info.isShortcut() || info.isJunction()) {
            package.problems.append(QStringLiteral("%1 is a link; a skill may only hold its own files.").arg(relative));
            continue;
        }
        if (relative.startsWith(QStringLiteral("../")) || relative.contains(QStringLiteral("/../"))) {
            package.problems.append(QStringLiteral("%1 is outside the skill's folder.").arg(relative));
            continue;
        }
        if (info.size() > maximumFileBytes) {
            package.problems.append(QStringLiteral("%1 is larger than 2 MB.").arg(relative));
            continue;
        }
        files.append({relative, info.size()});
        total += info.size();
    }
    if (files.size() > maximumFiles) {
        package.problems.append(QStringLiteral("A skill holds at most %1 files.").arg(maximumFiles));
    }
    if (total > maximumPackageBytes) {
        package.problems.append(QStringLiteral("A skill holds at most 16 MB."));
    }
    std::sort(files.begin(), files.end(), [](const File &a, const File &b) { return a.path < b.path; });
    for (const File &file : std::as_const(files)) {
        QFile content(QDir(root).filePath(file.path));
        if (content.open(QIODevice::ReadOnly)) {
            hash.addData(file.path.toUtf8());
            hash.addData(QByteArrayLiteral("\0"));
            hash.addData(content.readAll());
        }
    }
    package.files = files;
    package.hash = QString::fromLatin1(hash.result().toHex());

    // Relative Markdown links must resolve inside the package.
    static const QRegularExpression link(QStringLiteral(R"(\]\(([^)\s#]+)(?:#[^)]*)?\))"));
    for (auto match = link.globalMatch(package.body); match.hasNext();) {
        const QString target = match.next().captured(1);
        if (target.contains(QStringLiteral("://")) || target.startsWith(QStringLiteral("mailto:"))) {
            continue;
        }
        const QString clean = QDir::cleanPath(target);
        const bool present = std::any_of(files.begin(), files.end(), [&](const File &file) { return file.path == clean; });
        if (!present) {
            package.problems.append(QStringLiteral("The instructions link to %1, which isn't in the skill.").arg(target));
        }
    }
    return package;
}

QString readFile(const Package &package, const QString &relativePath, qint64 maxBytes, QString *error)
{
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(relativePath));
    const bool present = std::any_of(package.files.begin(), package.files.end(), [&](const File &file) { return file.path == clean; });
    if (!present) {
        *error = QStringLiteral("%1 isn't a file of the skill %2.").arg(relativePath, package.name);
        return {};
    }
    QFile file(QDir(package.directory).filePath(clean));
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("%1 can't be read.").arg(relativePath);
        return {};
    }
    const QByteArray bytes = file.read(maxBytes + 1);
    if (bytes.contains('\0')) {
        *error = QStringLiteral("%1 isn't text.").arg(relativePath);
        return {};
    }
    QString text = QString::fromUtf8(bytes.left(maxBytes));
    if (bytes.size() > maxBytes) {
        text += QStringLiteral("\n[… cut at %1 bytes]").arg(maxBytes);
    }
    return text;
}
}
