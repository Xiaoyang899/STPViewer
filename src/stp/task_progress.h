#pragma once

#include "cad_document.h"
#include <QProgressBar>
#include <QTimer>
#include <algorithm>

namespace Stp {
// Negative values indicate a stage without a measurable total. Keep the last
// known fraction so switching back to a measured stage never moves backwards.
class TaskProgressBar final : public QProgressBar {
public:
    explicit TaskProgressBar(QWidget* parent = nullptr) : QProgressBar(parent)
    {
        setObjectName(QStringLiteral("taskProgress"));
        setAccessibleName(QStringLiteral("任务进度"));
        setMinimumWidth(240);
        setMinimumHeight(18);
        setFormat(QStringLiteral("%p%"));
        setAlignment(Qt::AlignCenter);
        linger.setSingleShot(true);
        connect(&linger, &QTimer::timeout, this, &QWidget::hide);
        hide();
    }

    void begin()
    {
        linger.stop();
        last = 0;
        setRange(0,100);
        setValue(0);
        show();
    }

    void report(int percent)
    {
        if (percent < 0) {
            setRange(0,0);
            return;
        }
        last = std::clamp(percent, last, 100);
        setRange(0,100);
        setValue(last);
    }

    void complete()
    {
        report(100);
        show();
        linger.start(1000);
    }
private:
    int last = 0;
    QTimer linger;
};

inline ProgressCallback progressRange(const ProgressCallback& callback, int begin, int end)
{
    if (!callback) return {};
    return [callback,begin,end](int percent, const QString& stage) {
        callback(percent < 0 ? -1 : begin + (end-begin)*std::min(percent,100)/100, stage);
    };
}
} // namespace Stp
