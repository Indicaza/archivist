#include "App/Services/qml_services.h"

#include "App/Domains/Account/account_store.h"
#include "App/Domains/Account/hat_store.h"
#include "App/Domains/Account/memory_inspector_store.h"
#include "App/Domains/Account/memory_manager_store.h"
#include "App/Domains/Agent/agent_draft_store.h"
#include "App/Domains/Agent/agent_store.h"
#include "App/Domains/Studio/studio_store.h"
#include "App/Domains/Capabilities/capability_store.h"
#include "App/Domains/Chat/chat_draft_store.h"
#include "App/Domains/Chat/chat_store.h"
#include "App/Domains/Chat/chat_text_item.h"
#include "App/Domains/Chat/chat_ui.h"
#include "App/Domains/Chat/message_block_parser.h"
#include "App/Domains/Collection/collection_store.h"
#include "App/Domains/Documents/document_store.h"
#include "App/Domains/Files/document_preview_service.h"
#include "App/Domains/Files/markdown_document_bridge.h"
#include "App/Domains/Home/home_store.h"
#include "App/Domains/Lab/lab_store.h"
#include "App/Domains/Onboarding/onboarding_store.h"
#include "App/Domains/Library/library_store.h"
#include "App/Domains/Shell/shell_store.h"
#include "App/Domains/Toolbox/toolbox_store.h"
#include "App/Domains/Tutorials/tutorial_store.h"
#include "App/Domains/Workspace/workspace_store.h"
#include "App/Domains/Worktree/worktree_store.h"
#include "App/Services/interface_scale.h"
#include "App/Services/live_recorder.h"
#include "App/Services/runtime_trace_store.h"
#include "App/Services/workspace_state_store.h"
#include "Core/Domains/AI/ai_settings.h"
#include "Core/Domains/Ide/ide_server.h"
#include "Core/Domains/Knowledge/knowledge_service.h"
#include "Core/Domains/Preparation/preparation_service.h"
#include "Core/Domains/Retrieval/semantic_index_service.h"
#include "Core/Domains/Themes/code_theme_library.h"
#include "Core/core_runtime.h"

#include <QMetaEnum>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QStringList>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace
{
template <typename T>
QmlService singleton(const char *qmlName)
{
    return {qmlName, &T::staticMetaObject, true};
}

template <typename T>
QmlService creatable(const char *qmlName)
{
    return {qmlName, &T::staticMetaObject, false};
}

QString quoted(const QString &text)
{
    QString escaped = text;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

// A C++ type name as qmltypes writes it: the bare type plus flags.
QString typeFields(QByteArray typeName)
{
    QStringList fields;
    bool list = false;
    if (typeName.startsWith("QQmlListProperty<") && typeName.endsWith('>')) {
        typeName = typeName.mid(17, typeName.size() - 18);
        list = true;
    }
    const bool pointer = typeName.endsWith('*');
    if (pointer) {
        typeName.chop(1);
    }
    fields << QStringLiteral("type: ") + quoted(QString::fromLatin1(typeName.trimmed()));
    if (list) {
        fields << QStringLiteral("isList: true");
    }
    if (pointer) {
        fields << QStringLiteral("isPointer: true");
    }
    return fields.join(QStringLiteral("; "));
}

// The first Qt class above the type: its members come from Qt's own metadata.
const QMetaObject *qtBase(const QMetaObject *metaObject)
{
    const QMetaObject *base = metaObject->superClass();
    while (base && !QByteArray(base->className()).startsWith('Q')) {
        base = base->superClass();
    }
    return base;
}

void writeComponent(QStringList &out, const QmlService &service)
{
    const QMetaObject *meta = service.metaObject;
    const QMetaObject *base = qtBase(meta);
    const int enumOffset = base ? base->enumeratorCount() : 0;
    const int propertyOffset = base ? base->propertyCount() : 0;
    const int methodOffset = base ? base->methodCount() : 0;

    out << QStringLiteral("    Component {");
    out << QStringLiteral("        name: ") + quoted(QString::fromLatin1(meta->className()));
    if (base) {
        out << QStringLiteral("        prototype: ") + quoted(QString::fromLatin1(base->className()));
    }
    out << QStringLiteral("        exports: [") + quoted(QStringLiteral("%1/%2 1.0").arg(QString::fromLatin1(QmlServices::moduleUri), QString::fromLatin1(service.qmlName))) + QLatin1Char(']');
    out << QStringLiteral("        exportMetaObjectRevisions: [256]");
    if (service.singleton) {
        out << QStringLiteral("        isSingleton: true");
        out << QStringLiteral("        isCreatable: false");
    }

    for (int index = enumOffset; index < meta->enumeratorCount(); ++index) {
        const QMetaEnum metaEnum = meta->enumerator(index);
        QStringList values;
        for (int key = 0; key < metaEnum.keyCount(); ++key) {
            values << quoted(QString::fromLatin1(metaEnum.key(key)));
        }
        out << QStringLiteral("        Enum {");
        out << QStringLiteral("            name: ") + quoted(QString::fromLatin1(metaEnum.name()));
        if (metaEnum.isFlag()) {
            out << QStringLiteral("            isFlag: true");
        }
        out << QStringLiteral("            values: [") + values.join(QStringLiteral(", ")) + QLatin1Char(']');
        out << QStringLiteral("        }");
    }

    for (int index = propertyOffset; index < meta->propertyCount(); ++index) {
        const QMetaProperty property = meta->property(index);
        QString line = QStringLiteral("        Property { name: ") + quoted(QString::fromLatin1(property.name()))
            + QStringLiteral("; ") + typeFields(property.typeName());
        if (!property.isWritable()) {
            line += QStringLiteral("; isReadonly: true");
        }
        if (property.hasNotifySignal()) {
            line += QStringLiteral("; notify: ") + quoted(QString::fromLatin1(property.notifySignal().name()));
        }
        out << line + QStringLiteral(" }");
    }

    for (int index = methodOffset; index < meta->methodCount(); ++index) {
        const QMetaMethod method = meta->method(index);
        if (method.access() != QMetaMethod::Public || method.methodType() == QMetaMethod::Constructor) {
            continue;
        }
        const bool signal = method.methodType() == QMetaMethod::Signal;
        out << (signal ? QStringLiteral("        Signal {") : QStringLiteral("        Method {"));
        out << QStringLiteral("            name: ") + quoted(QString::fromLatin1(method.name()));
        const QByteArray returnType = method.typeName();
        if (!signal && !returnType.isEmpty() && returnType != "void") {
            out << QStringLiteral("            ") + typeFields(returnType);
        }
        if (method.attributes() & QMetaMethod::Cloned) {
            out << QStringLiteral("            isCloned: true");
        }
        const QList<QByteArray> names = method.parameterNames();
        const QList<QByteArray> types = method.parameterTypes();
        for (int parameter = 0; parameter < types.size(); ++parameter) {
            const QByteArray name = parameter < names.size() ? names.at(parameter) : QByteArray();
            out << QStringLiteral("            Parameter { name: ") + quoted(QString::fromLatin1(name)) + QStringLiteral("; ")
                    + typeFields(types.at(parameter)) + QStringLiteral(" }");
        }
        out << QStringLiteral("        }");
    }

    out << QStringLiteral("    }");
}
}

namespace QmlServices
{
const QList<QmlService> &all()
{
    // Sorted by QML name, as plugins.qmltypes lists them.
    static const QList<QmlService> services = [] {
        QList<QmlService> list{
            singleton<AccountStore>("Account"),
            singleton<HatStore>("Hats"),
            singleton<AgentStore>("AgentStore"),
            singleton<AgentDraftStore>("AgentDraftStore"),
            singleton<AISettings>("AISettings"),
            creatable<ChatTextItem>("ChatText"),
            singleton<ChatDraftStore>("ChatDrafts"),
            singleton<ChatStore>("ChatStore"),
            singleton<ChatUi>("ChatUi"),
            singleton<CapabilityStore>("Capabilities"),
            singleton<CodeThemeLibrary>("CodeThemes"),
            singleton<CollectionStore>("CollectionStore"),
            singleton<CoreRuntime>("Core"),
            singleton<WorkspaceStore>("Docking"),
            creatable<DocumentPreviewService>("DocumentPreviewService"),
            singleton<DocumentStore>("Documents"),
            singleton<HomeStore>("HomeStore"),
            singleton<IdeServer>("IdeServer"),
            singleton<InterfaceScale>("InterfaceScale"),
            singleton<LabStore>("Lab"),
            singleton<LibraryStore>("LibraryStore"),
            singleton<LiveRecorder>("LiveRecorder"),
            singleton<MarkdownDocumentBridge>("MarkdownDocumentBridge"),
            singleton<MemoryInspectorStore>("Memories"),
            singleton<MemoryManagerStore>("MemoryManager"),
            singleton<MessageBlockParser>("MessageBlocks"),
            singleton<OnboardingStore>("Onboarding"),
            singleton<Preparation::PreparationService>("Preparation"),
            singleton<RuntimeTraceStore>("RuntimeTrace"),
            singleton<Retrieval::SemanticIndexService>("SemanticIndex"),
            singleton<ShellStore>("Shell"),
            singleton<StudioStore>("Studio"),
            singleton<ToolboxStore>("Toolbox"),
            singleton<TutorialStore>("Tutorials"),
            singleton<Knowledge::KnowledgeService>("Wiki"),
            singleton<WorkspaceStateStore>("WorkspaceState"),
            singleton<WorktreeStore>("WorktreeStore"),
        };
        std::sort(list.begin(), list.end(), [](const QmlService &left, const QmlService &right) {
            return qstrcmp(left.qmlName, right.qmlName) < 0;
        });
        return list;
    }();
    return services;
}

const QmlService *find(const QMetaObject *metaObject)
{
    for (const QmlService &service : all()) {
        if (service.metaObject == metaObject) {
            return &service;
        }
    }
    return nullptr;
}

QString qmlTypesDocument()
{
    QStringList out;
    out << QStringLiteral("import QtQuick.tooling 1.2");
    out << QString();
    out << QStringLiteral("// Generated by `archivist-qt --qml-types` from frontend/src/App/Services/qml_services.cpp.");
    out << QStringLiteral("// Tooling metadata for qmlls and qmllint only; the app does not load it.");
    out << QStringLiteral("// Regenerate with `npm run qml:types` after changing a registered C++ type.");
    out << QStringLiteral("Module {");
    bool first = true;
    for (const QmlService &service : all()) {
        if (!first) {
            out << QString();
        }
        first = false;
        writeComponent(out, service);
    }
    out << QStringLiteral("}");
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

void missing(const QMetaObject *metaObject)
{
    std::fprintf(stderr,
        "[QML] %s is registered with Archivist.Services but has no matching row in "
        "frontend/src/App/Services/qml_services.cpp. Add it there, then run npm run qml:types.\n",
        metaObject->className());
    std::abort();
}
}
