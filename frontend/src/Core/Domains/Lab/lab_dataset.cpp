#include "Core/Domains/Lab/lab_dataset.h"

#include "Core/Domains/Lab/lab_schema.h"
#include "Core/Domains/Lab/lab_timeline.h"
#include "Core/Domains/Studio/studio_yaml.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>

namespace Lab
{
namespace
{
// A dataset path stays inside the dataset: relative, no "..", and not
// through a link that leads out. Returns the resolved path, or empty with
// `problem` saying why.
QString insideDataset(const QString &root, const QString &relative, QString *problem)
{
    const QString trimmed = relative.trimmed();
    if (trimmed.isEmpty()) {
        *problem = QStringLiteral("is empty");
        return {};
    }
    if (QDir::isAbsolutePath(trimmed) || trimmed.startsWith(QLatin1Char('/')) || trimmed.startsWith(QLatin1Char('\\'))
        || (trimmed.size() > 1 && trimmed.at(1) == QLatin1Char(':'))) {
        *problem = QStringLiteral("is an absolute path; use a path relative to the dataset folder");
        return {};
    }
    for (const QString &segment : trimmed.split(QRegularExpression(QStringLiteral("[/\\\\]")), Qt::SkipEmptyParts)) {
        if (segment == QStringLiteral("..")) {
            *problem = QStringLiteral("climbs out of the dataset folder (\"..\")");
            return {};
        }
    }
    const QString resolved = QDir(root).filePath(trimmed);
    const QString canonicalRoot = QFileInfo(root).canonicalFilePath();
    const QString canonical = QFileInfo(resolved).canonicalFilePath();
    if (!canonical.isEmpty() && canonical != canonicalRoot && !canonical.startsWith(canonicalRoot + QLatin1Char('/'))) {
        *problem = QStringLiteral("leads out of the dataset folder through a link");
        return {};
    }
    return resolved;
}

std::optional<QVariantMap> readYaml(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) {
            *error = QStringLiteral("Can't read %1.").arg(path);
        }
        return std::nullopt;
    }
    StudioYaml::Error yamlError;
    const auto parsed = StudioYaml::parse(QString::fromUtf8(file.readAll()), &yamlError);
    if (!parsed || parsed->typeId() != QMetaType::QVariantMap) {
        if (error) {
            *error = QStringLiteral("%1, line %2: %3").arg(QFileInfo(path).fileName()).arg(yamlError.line).arg(parsed ? QStringLiteral("expected a map") : yamlError.message);
        }
        return std::nullopt;
    }
    return parsed->toMap();
}

QStringList strings(const QVariant &value)
{
    QStringList out;
    for (const QVariant &item : value.toList()) {
        out.append(item.toString());
    }
    return out;
}

QVariantMap findById(const QVariantList &list, const QString &id)
{
    for (const QVariant &item : list) {
        if (item.toMap().value(QStringLiteral("id")).toString() == id) {
            return item.toMap();
        }
    }
    return {};
}

QString repositoryDatasets()
{
#ifdef ARCHIVIST_REPOSITORY_ROOT
    return QDir(QStringLiteral(ARCHIVIST_REPOSITORY_ROOT)).filePath(QStringLiteral("lab/datasets"));
#else
    return {};
#endif
}
} // namespace

QStringList Dataset::hatIds() const
{
    QStringList ids;
    for (const QVariant &item : manifest.value(QStringLiteral("hats")).toList()) {
        ids.append(item.toMap().value(QStringLiteral("id")).toString());
    }
    return ids;
}

QVariantMap Dataset::hat(const QString &id) const
{
    return findById(manifest.value(QStringLiteral("hats")).toList(), id);
}

QVariantMap Dataset::library(const QString &id) const
{
    return findById(manifest.value(QStringLiteral("libraries")).toList(), id);
}

QVariantMap Dataset::conversation(const QString &id) const
{
    return findById(manifest.value(QStringLiteral("conversations")).toList(), id);
}

QStringList Dataset::canaries() const
{
    return strings(manifest.value(QStringLiteral("canaries")));
}

QVariantMap Dataset::files() const
{
    QVariantMap out;
    for (const QVariant &item : manifest.value(QStringLiteral("libraries")).toList()) {
        const QVariantMap library = item.toMap();
        const QString root = QDir(directory).filePath(library.value(QStringLiteral("path")).toString());
        QStringList paths;
        QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            paths.append(QDir(root).relativeFilePath(it.next()));
        }
        std::sort(paths.begin(), paths.end());
        out.insert(library.value(QStringLiteral("id")).toString(), paths);
    }
    return out;
}

QVariantList Dataset::select(const QVariantMap &selection) const
{
    const QString split = selection.value(QStringLiteral("split"), QStringLiteral("dev")).toString();
    const QStringList ids = strings(selection.value(QStringLiteral("cases")));
    const QStringList tags = strings(selection.value(QStringLiteral("tags")));
    const QStringList domains = strings(selection.value(QStringLiteral("domains")));
    const int checkpoint = selection.value(QStringLiteral("checkpoint")).toInt();
    QVariantList out;
    for (const QVariant &item : cases) {
        const QVariantMap testCase = item.toMap();
        if (checkpoint > 0 && testCase.value(QStringLiteral("checkpoint")).toInt() != checkpoint) {
            continue;
        }
        if (split != QStringLiteral("all") && testCase.value(QStringLiteral("split")).toString() != split) {
            continue;
        }
        if (!ids.isEmpty() && !ids.contains(testCase.value(QStringLiteral("id")).toString())) {
            continue;
        }
        if (!domains.isEmpty() && !domains.contains(testCase.value(QStringLiteral("domain")).toString())) {
            continue;
        }
        if (!tags.isEmpty()) {
            const QStringList caseTags = strings(testCase.value(QStringLiteral("tags")));
            if (std::none_of(tags.begin(), tags.end(), [&caseTags](const QString &tag) { return caseTags.contains(tag); })) {
                continue;
            }
        }
        out.append(testCase);
    }
    return out;
}

QVariantMap Dataset::summary() const
{
    int dev = 0;
    int heldout = 0;
    int confirm = 0;
    QStringList domains;
    QStringList tags;
    for (const QVariant &item : cases) {
        const QVariantMap testCase = item.toMap();
        const QString split = testCase.value(QStringLiteral("split")).toString();
        (split == QStringLiteral("heldout") ? heldout : split == QStringLiteral("confirm") ? confirm : dev) += 1;
        const QString domain = testCase.value(QStringLiteral("domain")).toString();
        if (!domains.contains(domain)) {
            domains.append(domain);
        }
        for (const QString &tag : strings(testCase.value(QStringLiteral("tags")))) {
            if (!tags.contains(tag)) {
                tags.append(tag);
            }
        }
    }
    tags.sort();
    QVariantList libraries;
    for (const QVariant &item : manifest.value(QStringLiteral("libraries")).toList()) {
        const QVariantMap library = item.toMap();
        libraries.append(QVariantMap{{QStringLiteral("id"), library.value(QStringLiteral("id"))},
                                     {QStringLiteral("title"), library.value(QStringLiteral("title"))},
                                     {QStringLiteral("domain"), library.value(QStringLiteral("domain"))},
                                     {QStringLiteral("access"), library.value(QStringLiteral("access"))}});
    }
    QVariantList hats;
    for (const QVariant &item : manifest.value(QStringLiteral("hats")).toList()) {
        hats.append(QVariantMap{{QStringLiteral("id"), item.toMap().value(QStringLiteral("id"))}, {QStringLiteral("name"), item.toMap().value(QStringLiteral("name"))}});
    }
    return {
        {QStringLiteral("directory"), directory},
        {QStringLiteral("id"), id()},
        {QStringLiteral("version"), version()},
        {QStringLiteral("title"), manifest.value(QStringLiteral("title"))},
        {QStringLiteral("description"), manifest.value(QStringLiteral("description"))},
        {QStringLiteral("sha256"), sha256},
        {QStringLiteral("cases"), cases.size()},
        {QStringLiteral("splits"), QVariantMap{{QStringLiteral("dev"), dev}, {QStringLiteral("heldout"), heldout}, {QStringLiteral("confirm"), confirm}}},
        {QStringLiteral("domains"), domains},
        {QStringLiteral("tags"), tags},
        {QStringLiteral("libraries"), libraries},
        {QStringLiteral("hats"), hats},
    };
}

std::optional<Dataset> loadDataset(const QString &directory, QString *error)
{
    QStringList problems;
    const QString manifestPath = QDir(directory).filePath(QStringLiteral("dataset.yaml"));
    QString readError;
    const auto manifest = readYaml(manifestPath, &readError);
    if (!manifest) {
        if (error) {
            *error = readError;
        }
        return std::nullopt;
    }
    Dataset dataset;
    dataset.directory = QDir(directory).absolutePath();
    dataset.manifest = *manifest;
    if (manifest->value(QStringLiteral("schema")).toString() != datasetSchema || manifest->value(QStringLiteral("schemaVersion")).toInt() != datasetSchemaVersion) {
        problems.append(QStringLiteral("dataset.yaml must say schema: %1 and schemaVersion: %2.").arg(datasetSchema).arg(datasetSchemaVersion));
    }
    static const QRegularExpression idPattern(QStringLiteral("^[a-z0-9][a-z0-9.-]*$"));
    if (!idPattern.match(dataset.id()).hasMatch()) {
        problems.append(QStringLiteral("The dataset id must use lower-case letters, digits, dots and dashes."));
    }
    if (dataset.version() < 1) {
        problems.append(QStringLiteral("The dataset needs a version of 1 or more."));
    }

    QSet<QString> libraryIds;
    for (const QVariant &item : manifest->value(QStringLiteral("libraries")).toList()) {
        const QVariantMap library = item.toMap();
        const QString id = library.value(QStringLiteral("id")).toString();
        const QString path = library.value(QStringLiteral("path")).toString();
        if (id.isEmpty() || libraryIds.contains(id)) {
            problems.append(QStringLiteral("Every Library needs a unique id (\"%1\").").arg(id));
        }
        libraryIds.insert(id);
        QString problem;
        const QString resolved = insideDataset(dataset.directory, path, &problem);
        if (resolved.isEmpty()) {
            problems.append(QStringLiteral("Library %1's folder \"%2\" %3.").arg(id, path, problem));
        } else if (!QFileInfo(resolved).isDir()) {
            problems.append(QStringLiteral("Library %1's folder \"%2\" isn't a folder in the dataset.").arg(id, path));
        }
        const QString access = library.value(QStringLiteral("access"), QStringLiteral("open")).toString();
        if (access != QStringLiteral("open") && access != QStringLiteral("restricted")) {
            problems.append(QStringLiteral("Library %1: access must be open or restricted.").arg(id));
        }
        // A Git Library (lab_fixtures.cpp, commitLibrary).
        if (const QString committed = library.value(QStringLiteral("committedFrom")).toString(); !committed.isEmpty()) {
            QString committedProblem;
            const QString committedPath = insideDataset(dataset.directory, committed, &committedProblem);
            if (!library.value(QStringLiteral("git")).toBool()) {
                problems.append(QStringLiteral("Library %1: committedFrom needs git: true.").arg(id));
            } else if (committedPath.isEmpty() || !QFileInfo(committedPath).isDir()) {
                problems.append(QStringLiteral("Library %1's committedFrom \"%2\" isn't a folder in the dataset.").arg(id, committed));
            }
        }
        for (const QString &file : strings(library.value(QStringLiteral("uncommitted")))) {
            if (file.contains(QStringLiteral("..")) || QDir::isAbsolutePath(file)) {
                problems.append(QStringLiteral("Library %1: uncommitted paths are relative to the Library.").arg(id));
            }
        }
    }
    QSet<QString> hats;
    for (const QVariant &item : manifest->value(QStringLiteral("hats")).toList()) {
        hats.insert(item.toMap().value(QStringLiteral("id")).toString());
    }
    QSet<QString> conversations;
    for (const QVariant &item : manifest->value(QStringLiteral("conversations")).toList()) {
        const QVariantMap conversation = item.toMap();
        conversations.insert(conversation.value(QStringLiteral("id")).toString());
        const QString library = conversation.value(QStringLiteral("library")).toString();
        if (!library.isEmpty() && !libraryIds.contains(library)) {
            problems.append(QStringLiteral("Conversation %1 names an unknown Library %2.").arg(conversation.value(QStringLiteral("id")).toString(), library));
        }
        const QString hat = conversation.value(QStringLiteral("hat")).toString();
        if (!hat.isEmpty() && !hats.contains(hat)) {
            problems.append(QStringLiteral("Conversation %1 names an unknown Hat %2.").arg(conversation.value(QStringLiteral("id")).toString(), hat));
        }
        const QString agent = conversation.value(QStringLiteral("agent"), QStringLiteral("subject")).toString();
        if (agent != QStringLiteral("subject") && agent != QStringLiteral("other")) {
            problems.append(QStringLiteral("Conversation %1: agent must be subject or other.").arg(conversation.value(QStringLiteral("id")).toString()));
        }
        bool wholeDays = true;
        const int daysAgo = conversation.value(QStringLiteral("daysAgo"), 0).toInt(&wholeDays);
        if (!wholeDays || daysAgo < 0 || daysAgo > 3650) {
            problems.append(QStringLiteral("Conversation %1: daysAgo must be a whole number of days from 0 to 3650.").arg(conversation.value(QStringLiteral("id")).toString()));
        }
    }
    for (const QVariant &item : manifest->value(QStringLiteral("observations")).toList()) {
        const QVariantMap observation = item.toMap();
        const QString id = observation.value(QStringLiteral("id")).toString();
        const QString hat = observation.value(QStringLiteral("hat")).toString();
        const QString status = observation.value(QStringLiteral("status")).toString();
        if (!hat.isEmpty() && !hats.contains(hat)) {
            problems.append(QStringLiteral("Observation %1 names an unknown Hat %2.").arg(id, hat));
        }
        if (status != QStringLiteral("approved") && status != QStringLiteral("suggested")) {
            problems.append(QStringLiteral("Observation %1: status must be approved or suggested.").arg(id));
        } else if (status == QStringLiteral("suggested") && hat.isEmpty()) {
            problems.append(QStringLiteral("Observation %1: a suggestion belongs to one Hat (learned notes are never global).").arg(id));
        }
        if (observation.value(QStringLiteral("content")).toString().trimmed().isEmpty()) {
            problems.append(QStringLiteral("Observation %1 has no content.").arg(id));
        }
    }
    for (const QVariant &item : manifest->value(QStringLiteral("wiki")).toList()) {
        const QVariantMap page = item.toMap();
        const QString title = page.value(QStringLiteral("title")).toString();
        if (!libraryIds.contains(page.value(QStringLiteral("library")).toString())) {
            problems.append(QStringLiteral("Wiki page \"%1\" names an unknown Library.").arg(title));
        }
        if (title.trimmed().isEmpty() || page.value(QStringLiteral("claims")).toList().isEmpty()) {
            problems.append(QStringLiteral("Wiki page \"%1\" needs a title and at least one claim.").arg(title));
        }
    }

    QSet<int> checkpoints;
    if (const QString timelineFile = manifest->value(QStringLiteral("timeline")).toString(); !timelineFile.isEmpty()) {
        QString problem;
        const QString path = insideDataset(dataset.directory, timelineFile, &problem);
        QString readError;
        const auto timeline = path.isEmpty() ? std::nullopt : readYaml(path, &readError);
        if (path.isEmpty()) {
            problems.append(QStringLiteral("Timeline \"%1\" %2.").arg(timelineFile, problem));
        } else if (!timeline) {
            problems.append(readError);
        } else {
            QStringList timelineProblems;
            Timeline::validate(*timeline, QStringList(libraryIds.begin(), libraryIds.end()), QStringList(hats.begin(), hats.end()), &timelineProblems);
            problems.append(timelineProblems);
            dataset.timeline = *timeline;
            for (const QVariant &checkpoint : timeline->value(QStringLiteral("checkpoints")).toList()) {
                checkpoints.insert(checkpoint.toInt());
            }
        }
    }

    QSet<QString> caseIds;
    for (const QString &caseFile : strings(manifest->value(QStringLiteral("caseFiles")))) {
        QString problem;
        const QString path = insideDataset(dataset.directory, caseFile, &problem);
        if (path.isEmpty()) {
            problems.append(QStringLiteral("Case file \"%1\" %2.").arg(caseFile, problem));
            continue;
        }
        if (!QFileInfo::exists(path) && caseFile.endsWith(QStringLiteral("feedback.yaml"))) {
            continue; // made on first use
        }
        QString caseError;
        const auto content = readYaml(path, &caseError);
        if (!content) {
            problems.append(caseError);
            continue;
        }
        for (const QVariant &item : content->value(QStringLiteral("cases")).toList()) {
            QVariantMap testCase = item.toMap();
            const QString id = testCase.value(QStringLiteral("id")).toString();
            const QString where = QStringLiteral("%1: case %2").arg(caseFile, id);
            if (!idPattern.match(id).hasMatch() || caseIds.contains(id)) {
                problems.append(QStringLiteral("%1: ids are unique, lower-case, digits, dots and dashes.").arg(where));
            }
            caseIds.insert(id);
            const QString split = testCase.value(QStringLiteral("split")).toString();
            // confirm: cases written after development decisions were frozen,
            // run once to confirm them (LAB.md, "Splits").
            if (split != QStringLiteral("dev") && split != QStringLiteral("heldout") && split != QStringLiteral("confirm")) {
                problems.append(QStringLiteral("%1: split must be dev, heldout or confirm.").arg(where));
            }
            if (!libraryIds.contains(testCase.value(QStringLiteral("library")).toString())) {
                problems.append(QStringLiteral("%1: unknown Library.").arg(where));
            } else if (dataset.library(testCase.value(QStringLiteral("library")).toString()).value(QStringLiteral("access")).toString() == QStringLiteral("restricted")) {
                problems.append(QStringLiteral("%1: a case can't run in a restricted Library.").arg(where));
            }
            if (testCase.value(QStringLiteral("question")).toString().trimmed().isEmpty()) {
                problems.append(QStringLiteral("%1: no question.").arg(where));
            }
            const QVariantMap expected = testCase.value(QStringLiteral("expected")).toMap();
            if (!expected.value(QStringLiteral("abstain")).toBool() && strings(expected.value(QStringLiteral("answers"))).isEmpty()) {
                problems.append(QStringLiteral("%1: expected.answers is empty and the case doesn't expect an abstention.").arg(where));
            }
            const QString hat = testCase.value(QStringLiteral("hat")).toString();
            if (!hat.isEmpty() && !hats.contains(hat)) {
                problems.append(QStringLiteral("%1: unknown Hat %2.").arg(where, hat));
            }
            if (!dataset.timeline.isEmpty() && !checkpoints.contains(testCase.value(QStringLiteral("checkpoint")).toInt())) {
                problems.append(QStringLiteral("%1: checkpoint must be one of the timeline's checkpoints.").arg(where));
            }
            const QString conversation = testCase.value(QStringLiteral("conversation")).toString();
            if (!conversation.isEmpty() && !conversations.contains(conversation)) {
                problems.append(QStringLiteral("%1: unknown conversation %2.").arg(where, conversation));
            }
            testCase.insert(QStringLiteral("caseFile"), caseFile);
            dataset.cases.append(testCase);
        }
    }

    // Every file, hashed in path order: the dataset's identity. A link that
    // leads out of the dataset is refused: copying it would bring outside
    // files (the person's own, say) into an experiment.
    QStringList paths;
    const QString canonicalRoot = QFileInfo(dataset.directory).canonicalFilePath();
    QDirIterator it(dataset.directory, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString absolute = it.next();
        const QFileInfo info(absolute);
        const QString path = QDir(dataset.directory).relativeFilePath(absolute);
        if (info.isSymLink()) {
            const QString target = info.canonicalFilePath();
            if (target.isEmpty() || (target != canonicalRoot && !target.startsWith(canonicalRoot + QLatin1Char('/')))) {
                problems.append(QStringLiteral("%1 is a link that leads out of the dataset folder.").arg(path));
                continue;
            }
        }
        if (info.isFile() && !path.startsWith(QLatin1Char('.'))) {
            paths.append(path);
        }
    }
    std::sort(paths.begin(), paths.end());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const QString &path : std::as_const(paths)) {
        QFile file(QDir(dataset.directory).filePath(path));
        if (file.open(QIODevice::ReadOnly)) {
            hash.addData(path.toUtf8());
            hash.addData(QByteArrayView("\0", 1));
            hash.addData(QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256));
        }
    }
    dataset.sha256 = QString::fromLatin1(hash.result().toHex());
    dataset.fileList = paths;

    // Every relevant and forbidden source must exist in the case's Library.
    const QVariantMap files = dataset.files();
    for (const QVariant &item : std::as_const(dataset.cases)) {
        const QVariantMap testCase = item.toMap();
        const QStringList libraryFiles = files.value(testCase.value(QStringLiteral("library")).toString()).toStringList();
        const QVariantMap sources = testCase.value(QStringLiteral("sources")).toMap();
        for (const QString &key : {QStringLiteral("relevant"), QStringLiteral("forbidden")}) {
            for (const QString &path : strings(sources.value(key))) {
                if (!libraryFiles.contains(path)) {
                    problems.append(QStringLiteral("case %1: %2 source %3 isn't in Library %4.")
                                        .arg(testCase.value(QStringLiteral("id")).toString(), key, path, testCase.value(QStringLiteral("library")).toString()));
                }
            }
        }
    }

    if (!problems.isEmpty()) {
        if (error) {
            *error = problems.join(QLatin1Char('\n'));
        }
        return std::nullopt;
    }
    return dataset;
}

QStringList datasetSearchPath(const QString &labRoot)
{
    QStringList folders;
    const QString fromEnvironment = qEnvironmentVariable("ARCHIVIST_LAB_DATASETS");
    if (!fromEnvironment.isEmpty()) {
        folders.append(fromEnvironment.split(QDir::listSeparator(), Qt::SkipEmptyParts));
    }
    const QString repository = repositoryDatasets();
    if (!repository.isEmpty()) {
        folders.append(repository);
    }
    if (!labRoot.isEmpty()) {
        folders.append(QDir(labRoot).filePath(QStringLiteral("datasets")));
    }
    return folders;
}

QVariantList listDatasets(const QString &labRoot)
{
    QVariantList out;
    QSet<QString> seen;
    for (const QString &folder : datasetSearchPath(labRoot)) {
        const QFileInfoList entries = QDir(folder).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &entry : entries) {
            if (!QFileInfo::exists(QDir(entry.absoluteFilePath()).filePath(QStringLiteral("dataset.yaml")))) {
                continue;
            }
            const QString canonical = entry.canonicalFilePath();
            if (seen.contains(canonical)) {
                continue;
            }
            seen.insert(canonical);
            QString error;
            const auto dataset = loadDataset(entry.absoluteFilePath(), &error);
            if (dataset) {
                out.append(dataset->summary());
            } else {
                out.append(QVariantMap{{QStringLiteral("directory"), entry.absoluteFilePath()}, {QStringLiteral("id"), entry.fileName()}, {QStringLiteral("error"), error}});
            }
        }
    }
    return out;
}

QString findDataset(const QString &labRoot, const QString &id, int version)
{
    QString best;
    int bestVersion = -1;
    for (const QVariant &item : listDatasets(labRoot)) {
        const QVariantMap summary = item.toMap();
        if (summary.contains(QStringLiteral("error")) || summary.value(QStringLiteral("id")).toString() != id) {
            continue;
        }
        const int found = summary.value(QStringLiteral("version")).toInt();
        if ((version == 0 && found > bestVersion) || found == version) {
            best = summary.value(QStringLiteral("directory")).toString();
            bestVersion = found;
        }
    }
    return best;
}

QString appendFeedbackCase(const QString &directory, const QVariantMap &input, QString *error)
{
    const QString path = QDir(directory).filePath(QStringLiteral("cases/feedback.yaml"));
    QVariantMap content;
    if (QFileInfo::exists(path)) {
        QString readError;
        const auto existing = readYaml(path, &readError);
        if (!existing) {
            if (error) {
                *error = readError;
            }
            return {};
        }
        content = *existing;
    }
    QVariantList cases = content.value(QStringLiteral("cases")).toList();
    QVariantMap testCase = input;
    testCase.insert(QStringLiteral("split"), QStringLiteral("dev"));
    QStringList tags = strings(testCase.value(QStringLiteral("tags")));
    if (!tags.contains(QStringLiteral("human-feedback"))) {
        tags.append(QStringLiteral("human-feedback"));
    }
    testCase.insert(QStringLiteral("tags"), tags);
    // Case ids are unique across the dataset, or it stops loading. Feedback
    // given again on the same trial replaces its earlier case.
    QSet<QString> taken;
    if (const auto dataset = loadDataset(directory)) {
        for (const QVariant &item : dataset->cases) {
            if (!item.toMap().value(QStringLiteral("caseFile")).toString().endsWith(QStringLiteral("feedback.yaml"))) {
                taken.insert(item.toMap().value(QStringLiteral("id")).toString());
            }
        }
    }
    QString id = testCase.value(QStringLiteral("id")).toString();
    if (id.isEmpty()) {
        int next = cases.size() + 1;
        while (id.isEmpty() || taken.contains(id) || std::any_of(cases.cbegin(), cases.cend(), [&id](const QVariant &item) { return item.toMap().value(QStringLiteral("id")) == id; })) {
            id = QStringLiteral("feedback-%1").arg(next++);
        }
    } else if (taken.contains(id)) {
        if (error) {
            *error = QStringLiteral("The dataset already has a case %1 outside its feedback cases.").arg(id);
        }
        return {};
    }
    testCase.insert(QStringLiteral("id"), id);
    testCase.remove(QStringLiteral("caseFile"));
    const auto same = std::find_if(cases.begin(), cases.end(), [&id](const QVariant &item) { return item.toMap().value(QStringLiteral("id")) == id; });
    if (same != cases.end()) {
        *same = testCase;
    } else {
        cases.append(testCase);
    }
    content.insert(QStringLiteral("cases"), cases);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) {
            *error = QStringLiteral("Can't write %1.").arg(path);
        }
        return {};
    }
    file.write(QStringLiteral("# Development cases written from people's feedback in the Intelligence Lab.\n").toUtf8());
    file.write(StudioYaml::write(content, {QStringLiteral("cases"), QStringLiteral("id"), QStringLiteral("split"), QStringLiteral("domain"), QStringLiteral("library"),
                                           QStringLiteral("tags"), QStringLiteral("question"), QStringLiteral("expected"), QStringLiteral("sources")})
                   .toUtf8());
    if (!file.commit()) {
        if (error) {
            *error = QStringLiteral("Can't write %1.").arg(path);
        }
        return {};
    }
    return id;
}
}
