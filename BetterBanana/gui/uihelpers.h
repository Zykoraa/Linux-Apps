// betterbanana GUI - shared inline widget/label/protocol helpers across console modules.
#pragma once

#include "../common/protocol.h"
#include "knob.h"
#include "metrics.h"
#include "widgets.h"

#include <QEvent>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QObject>
#include <QPushButton>
#include <QString>
#include <QStyle>
#include <QVariant>
#include <cmath>
#include <cstdio>

inline constexpr const char* kBusLabel[bb::kBuses] = { "A1", "A2", "A3", "B1", "B2" };

inline constexpr const char* kStripTitle[bb::kStrips] = {
    "HW INPUT 1", "HW INPUT 2", "HW INPUT 3", "VAIO", "AUX", "VAIO3"
};

inline float sliderDb(int v) { return v / 10.0f; }
inline int   dbSlider(float d) { return int(std::lround(d * 10.0f)); }

inline QPushButton* makeToggle(const QString& text, const char* role, int h = 0)
{
    auto* b = new QPushButton(text);
    b->setCheckable(true);
    b->setFixedHeight(h > 0 ? h : bbui::rowH());
    b->setMinimumWidth(1);
    b->setProperty("role", role);
    return b;
}

inline QLabel* makeLabel(const QString& text, const char* role,
                         Qt::Alignment a = Qt::AlignHCenter)
{
    auto* l = new QLabel(text);
    l->setProperty("role", role);
    l->setAlignment(a);
    return l;
}

inline QLabel* makeHeader(const QString& text, const char* role,
                          Qt::Alignment a = Qt::AlignHCenter)
{
    auto* l = new ElidedLabel(text);
    l->setProperty("role", role);
    l->setAlignment(a);
    return l;
}

// Re-apply a dynamic property only when its value actually changes.
inline void restyle(QWidget* w, const char* name, bool on)
{
    if (w->property(name).toBool() == on) return;
    w->setProperty(name, on);
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

inline QString labelFor(bb::Shared* shm, bool strip, int idx, const QString& fallback)
{
    char ls[bb::kStrips][bb::kLabelLen], lb[bb::kBuses][bb::kLabelLen];
    for (int t = 0; t < 16; ++t) {
        if (bb::labels_read(shm->labels, ls, lb)) {
            const char* v = strip ? ls[idx] : lb[idx];
            return v[0] ? QString::fromUtf8(v) : fallback;
        }
    }
    return fallback;
}

inline void setLabel(bb::Shared* shm, bool strip, int idx, const QString& text)
{
    bb::ShmWriteLock lk;
    bb::seqlock_write_begin(shm->labels.seq);
    char* dst = strip ? shm->labels.strip[idx] : shm->labels.bus[idx];
    std::snprintf(dst, bb::kLabelLen, "%s", text.toUtf8().constData());
    bb::seqlock_write_end(shm->labels.seq);
}

inline void renameCardInteractive(QLabel* header, bb::Shared* shm, bool strip,
                                  int idx, const QString& fallback)
{
    bool ok = false;
    const QString cur = header->text();
    const QString v = QInputDialog::getText(header, "Rename", "Name:",
                                            QLineEdit::Normal, cur, &ok);
    if (!ok) return;
    setLabel(shm, strip, idx, v.trimmed());
    header->setText(v.trimmed().isEmpty() ? fallback : v.trimmed());
}

class RenameDblClickFilter : public QObject {
public:
    RenameDblClickFilter(QLabel* header, bb::Shared* shm, bool strip,
                         int idx, QString fallback)
        : QObject(header), m_header(header), m_shm(shm),
          m_strip(strip), m_idx(idx), m_fallback(std::move(fallback)) {}

protected:
    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (o == m_header && e->type() == QEvent::MouseButtonDblClick) {
            auto* me = static_cast<QMouseEvent*>(e);
            if (me->button() == Qt::LeftButton) {
                renameCardInteractive(m_header, m_shm, m_strip, m_idx, m_fallback);
                return true;
            }
        }
        return false;
    }

private:
    QLabel*     m_header;
    bb::Shared* m_shm;
    bool        m_strip;
    int         m_idx;
    QString     m_fallback;
};

inline void installRename(QLabel* header, bb::Shared* shm, bool strip, int idx,
                          const QString& fallback, QWidget* owner)
{
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    header->setToolTip(QObject::tr("Double-click or right-click to rename"));
    header->installEventFilter(new RenameDblClickFilter(header, shm, strip, idx, fallback));
    QObject::connect(header, &QLabel::customContextMenuRequested, owner,
                     [header, shm, strip, idx, fallback](const QPoint& pos) {
        QMenu m;
        QAction* ren = m.addAction("Rename...");
        QAction* def = m.addAction("Reset to default");
        QAction* got = m.exec(header->mapToGlobal(pos));
        if (got == ren) {
            renameCardInteractive(header, shm, strip, idx, fallback);
        } else if (got == def) {
            setLabel(shm, strip, idx, QString());
            header->setText(fallback);
        }
    });
}
