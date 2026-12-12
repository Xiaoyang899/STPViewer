#pragma once
#include "cad_document.h"

namespace Stp {
struct ExportScene;
struct HtmlAttachments {
    QString pdfPath, dxfPath;
};
void writeInteractiveHtml(const QString& path, const ExportScene& scene, std::atomic_bool& cancel,
                          const ProgressCallback& progress = {}, const HtmlAttachments& attachments = {});
void writeModelHtml(const QString& path, const ExportScene& scene, std::atomic_bool& cancel,
                    const ProgressCallback& progress = {});
}
