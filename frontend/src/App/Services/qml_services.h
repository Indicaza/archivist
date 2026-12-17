#pragma once

#include <QList>
#include <QMetaObject>
#include <QString>
#include <QtGlobal>
#include <qqml.h>

// Every C++ type QML imports from Archivist.Services, in one list (M1 9b).
//
// main.cpp registers through registerQmlService / registerQmlType, which
// take the QML name from this list, so a type that is registered but not
// listed stops the app at startup. The same list generates the tooling
// metadata in frontend/qml-tooling/Archivist/Services/plugins.qmltypes
// (`archivist-qt --qml-types`), and the qml-service-types test fails when
// that file no longer matches the C++ classes.
//
// Deliberately not listed: the context properties UiLab and
// ArchivistDiagnostics. They are not part of the module, only exist in
// some runs, and are read through ordinary property lookups.
struct QmlService
{
    const char *qmlName = nullptr;
    const QMetaObject *metaObject = nullptr;
    bool singleton = true;
};

namespace QmlServices
{
inline constexpr const char *moduleUri = "Archivist.Services";

const QList<QmlService> &all();
const QmlService *find(const QMetaObject *metaObject);
// The plugins.qmltypes document for every listed type.
QString qmlTypesDocument();
// Stops the app: a type was registered without a row in the list.
[[noreturn]] void missing(const QMetaObject *metaObject);
}

template <typename T>
void registerQmlService(T *instance)
{
    const QmlService *service = QmlServices::find(&T::staticMetaObject);
    if (!service || !service->singleton) {
        QmlServices::missing(&T::staticMetaObject);
    }
    qmlRegisterSingletonInstance(QmlServices::moduleUri, 1, 0, service->qmlName, instance);
}

template <typename T>
void registerQmlType()
{
    const QmlService *service = QmlServices::find(&T::staticMetaObject);
    if (!service || service->singleton) {
        QmlServices::missing(&T::staticMetaObject);
    }
    qmlRegisterType<T>(QmlServices::moduleUri, 1, 0, service->qmlName);
}
