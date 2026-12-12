#pragma once

#include "cad_document.h"
#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressScope.hxx>
#include <utility>

namespace Stp {
// OCCT may publish thousands of intermediate transfer ticks per part.
class StepTransferProgress final : public Message_ProgressIndicator {
public:
    StepTransferProgress(std::atomic_bool& cancel, ProgressCallback callback,
                         QString label, int begin, int end)
        : m_cancel(cancel), m_callback(std::move(callback)), m_label(std::move(label)),
          m_begin(begin), m_end(end), m_last(begin) {}
    Standard_Boolean UserBreak() override { return m_cancel.load(); }
protected:
    void Show(const Message_ProgressScope&, Standard_Boolean) override {
        const int percent=m_begin+int(GetPosition()*(m_end-m_begin));
        if (m_callback && percent>m_last) {
            m_last=percent;
            m_callback(percent,m_label);
        }
    }
private:
    std::atomic_bool& m_cancel;
    ProgressCallback m_callback;
    QString m_label;
    int m_begin, m_end, m_last;
};
} // namespace Stp
