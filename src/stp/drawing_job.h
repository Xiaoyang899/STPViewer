#pragma once
#include "drawing.h"
#include "export_scene.h"
#include <QByteArray>
#include <list>

namespace Stp {
// A cache belongs to one document window. All four fixed camera directions
// form one entry because every paper format uses the same world-space views.
class DrawingCache {
public:
    struct Entry { QByteArray key; DrawingViews views; bool exact; qsizetype bytes; };
    static QByteArray key(const ExportScene&);
    std::optional<Entry> get(const QByteArray& key);
    void put(const QByteArray& key, const DrawingViews&, bool exact);
    void clear() { m_entries.clear(); m_bytes = 0; }
private:
    std::list<Entry> m_entries;
    qsizetype m_bytes = 0;
};

DrawingViews runExactDrawingJob(const QString& program, const ExportScene& scene,
                               std::atomic_bool& cancel, const ProgressCallback& progress);
int drawingWorkerMain(const QString& directory, unsigned viewMask);
}
