/*
    The window frames of Windi: a flat title bar, wide buttons at the edge, round corners
    all the way round and a soft shadow. KWin loads this as a plugin.
    SPDX-License-Identifier: GPL-3.0-or-later
*/
#include <KDecoration3/DecoratedWindow>
#include <KDecoration3/Decoration>
#include <KDecoration3/DecorationButton>
#include <KDecoration3/DecorationButtonGroup>
#include <KDecoration3/DecorationSettings>
#include <KDecoration3/DecorationShadow>
#include <KPluginFactory>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QFile>
#include <QHash>
#include <QIcon>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>
#include <cmath>

using namespace KDecoration3;

namespace {
constexpr qreal Height = 34;      // of the title bar
constexpr qreal Radius = 10;      // of the corners
constexpr qreal ButtonWidth = 46;
constexpr int Reach = 34;         // how far the shadow goes

QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t, a.blueF() + (b.blueF() - a.blueF()) * t);
}

// the distance from a point to a rounded square around the middle of the picture
qreal distance(qreal x, qreal y, qreal half, qreal r)
{
    const qreal dx = std::abs(x) - (half - r), dy = std::abs(y) - (half - r);
    return std::hypot(std::max(dx, 0.0), std::max(dy, 0.0)) + std::min(std::max(dx, dy), 0.0) - r;
}

// KDE's apps go by plain names in Windi: "Files" instead of "Dolphin". Those names live in
// /usr/local/share/applications (made by scripts/friendly-names.py). The title bar uses them as
// well, so an app is called the same everywhere and shows the picture it has in the Start menu.
struct App {
    QString real, plain;
    QIcon icon;
};
const App &app(const QString &id)
{
    static QHash<QString, App> known;
    if (const auto it = known.constFind(id); it != known.constEnd()) return *it;
    App a;
    QFile file(QStringLiteral("/usr/local/share/applications/") + id + QStringLiteral(".desktop"));
    if (!id.isEmpty() && !id.contains(QLatin1Char('/')) && file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString here = QStringLiteral("Name[") + QLocale().name().section(QLatin1Char('_'), 0, 0) + QStringLiteral("]=");
        bool local = false;
        for (int groups = 0; !file.atEnd();) {
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            const auto value = [&line] { return line.section(QLatin1Char('='), 1); };
            if (line.startsWith(QLatin1Char('[')) && ++groups > 1) break;
            if (line.startsWith(here)) a.plain = value(), local = true;
            else if (line.startsWith(QLatin1String("Name=")) && !local) a.plain = value();
            else if (line.startsWith(QLatin1String("Icon="))) a.icon = QIcon::fromTheme(value());
            else if (line.startsWith(QLatin1String("Keywords="))) a.real = value().section(QLatin1Char(';'), 0, 0);
        }
    }
    return *known.insert(id, a);
}

std::shared_ptr<DecorationShadow> makeShadow(qreal strength)
{
    const int half = int(Radius) + 8, size = 2 * (half + Reach) + 1;
    const qreal drop = 6;         // the light comes from above
    QImage picture(size, size, QImage::Format_ARGB32_Premultiplied);
    picture.fill(Qt::transparent);
    for (int row = 0; row < size; ++row) {
        auto line = reinterpret_cast<QRgb *>(picture.scanLine(row));
        for (int col = 0; col < size; ++col) {
            const qreal x = col - size / 2, y = row - size / 2;
            if (distance(x, y, half - 1, Radius) < 0) continue;            // the window itself covers this part
            const qreal wide = std::clamp(1 - distance(x, y - drop, half, Radius) / (Reach - drop), 0.0, 1.0);
            const qreal close = std::clamp(1 - distance(x, y - 1, half, Radius) / 8, 0.0, 1.0);
            const qreal alpha = strength * (0.62 * std::pow(wide, 2.6) + 0.38 * close * close);
            line[col] = qRgba(0, 0, 0, int(255 * std::clamp(alpha, 0.0, 1.0)));
        }
    }
    auto shadow = std::make_shared<DecorationShadow>();
    shadow->setPadding(QMarginsF(Reach, Reach, Reach, Reach));
    shadow->setInnerShadowRect(QRectF(size / 2, size / 2, 1, 1));
    shadow->setShadow(picture);
    return shadow;
}
}

class Frame : public Decoration
{
    Q_OBJECT
public:
    explicit Frame(QObject *parent = nullptr, const QVariantList &args = QVariantList())
        : Decoration(parent, args)
    {
    }
    bool init() override;
    void paint(QPainter *painter, const QRectF &area) override;

    bool full() const { return window()->isMaximized(); }
    const App &owner() const { return app(window()->windowClass().section(QLatin1Char(' '), -1)); }
    QString title() const
    {
        QString text = window()->caption();
        const App &a = owner();
        if (a.real.isEmpty() || a.plain.isEmpty()) return text;
        if (text == a.real) return a.plain;
        const QString tail = QStringLiteral(" \u2014 ") + a.real;            // "Documents — Dolphin"
        const qsizetype at = text.lastIndexOf(tail), end = at + tail.size();
        if (at >= 0 && (end == text.size() || text.at(end) == QLatin1Char(' '))) text.replace(at + 3, a.real.size(), a.plain);
        return text;
    }
    QColor paper() const
    {
        return window()->color(window()->isActive() ? ColorGroup::Active : ColorGroup::Inactive, ColorRole::TitleBar);
    }
    QColor ink() const
    {
        return window()->color(window()->isActive() ? ColorGroup::Active : ColorGroup::Inactive, ColorRole::Foreground);
    }
    QPainterPath outline() const
    {
        QPainterPath path;
        const QRectF bar(0, 0, size().width(), borderTop());
        if (full()) {
            path.addRect(bar);
        } else {                  // round at the top; the lower half of the rounded shape hangs below the bar
            path.addRoundedRect(bar.adjusted(0, 0, 0, Radius), Radius, Radius);
            QPainterPath cut;
            cut.addRect(bar);
            path = path.intersected(cut);
        }
        return path;
    }

private:
    void layout();
    void refresh();
    DecorationButtonGroup *m_left = nullptr, *m_right = nullptr;
    static std::weak_ptr<DecorationShadow> s_active, s_resting;
    std::shared_ptr<DecorationShadow> m_active, m_resting;
};
std::weak_ptr<DecorationShadow> Frame::s_active, Frame::s_resting;

class Button : public DecorationButton
{
    Q_OBJECT
public:
    Button(DecorationButtonType type, Decoration *decoration, QObject *parent)
        : DecorationButton(type, decoration, parent)
    {
        setGeometry(QRectF(0, 0, type == DecorationButtonType::Menu ? 34 : type == DecorationButtonType::Spacer ? 12 : ButtonWidth, Height));
        m_fade.setDuration(110);
        connect(&m_fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) { m_hover = v.toReal(); update(); });
        connect(this, &DecorationButton::hoveredChanged, this, [this](bool in) {
            m_fade.stop();
            m_fade.setStartValue(m_hover);
            m_fade.setEndValue(in ? 1.0 : 0.0);
            m_fade.start();
        });
        if (type == DecorationButtonType::Maximize) {
            // the mouse rests on the button: show the Snap Layouts (the KWin script org.windi.snap)
            m_rest.setSingleShot(true);
            m_rest.setInterval(480);
            connect(&m_rest, &QTimer::timeout, this, [] {
                auto call = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/component/kwin"),
                                                           QStringLiteral("org.kde.kglobalaccel.Component"), QStringLiteral("invokeShortcut"));
                call << QStringLiteral("Windi Snap Layouts at the button");
                QDBusConnection::sessionBus().send(call);
            });
            connect(this, &DecorationButton::hoveredChanged, this, [this](bool in) { in && !isPressed() ? m_rest.start() : m_rest.stop(); });
            connect(this, &DecorationButton::pressed, this, [this] { m_rest.stop(); });
        }
        const auto repaint = [this] { update(); };
        connect(this, &DecorationButton::pressedChanged, this, repaint);
        connect(this, &DecorationButton::checkedChanged, this, repaint);
        const auto w = decoration->window();
        connect(w, &DecoratedWindow::iconChanged, this, repaint);
        connect(w, &DecoratedWindow::activeChanged, this, repaint);
        const auto show = [this, w] {
            switch (this->type()) {
            case DecorationButtonType::Close: setVisible(w->isCloseable()); break;
            case DecorationButtonType::Maximize: setVisible(w->isMaximizeable()); break;
            case DecorationButtonType::Minimize: setVisible(w->isMinimizeable()); break;
            case DecorationButtonType::ContextHelp: setVisible(w->providesContextHelp()); break;
            case DecorationButtonType::ApplicationMenu: setVisible(w->hasApplicationMenu()); break;
            default: break;
            }
        };
        show();
        connect(w, &DecoratedWindow::closeableChanged, this, show);
        connect(w, &DecoratedWindow::maximizeableChanged, this, show);
        connect(w, &DecoratedWindow::minimizeableChanged, this, show);
        connect(w, &DecoratedWindow::providesContextHelpChanged, this, show);
        connect(w, &DecoratedWindow::hasApplicationMenuChanged, this, show);
    }
    static DecorationButton *create(DecorationButtonType type, Decoration *decoration, QObject *parent) { return new Button(type, decoration, parent); }

    void paint(QPainter *painter, const QRectF &) override
    {
        const auto frame = qobject_cast<Frame *>(decoration());
        if (!frame || !isVisible() || type() == DecorationButtonType::Spacer) return;
        const QRectF box = geometry();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (type() == DecorationButtonType::Menu) {
            const QRectF spot(box.left() + 11, box.center().y() - 8, 16, 16);
            const QIcon &own = frame->owner().icon;
            (own.isNull() ? frame->window()->icon() : own).paint(painter, spot.toRect());
            painter->restore();
            return;
        }
        const bool close = type() == DecorationButtonType::Close;
        const QColor ink = frame->ink();
        QColor line = ink;
        if (m_hover > 0 || isPressed()) {
            QColor fill = close ? QColor(196, 43, 28) : ink;
            fill.setAlphaF(close ? (isPressed() ? 0.86 : 1.0) * std::max(m_hover, isPressed() ? 1.0 : 0.0) : (isPressed() ? 0.05 : 0.085 * m_hover));
            painter->save();
            painter->setClipPath(frame->outline());
            painter->fillRect(box, fill);
            painter->restore();
            if (close) line = mix(ink, Qt::white, std::max(m_hover, isPressed() ? 1.0 : 0.0));
        }
        // one-pixel lines on whole pixels, whatever the scale of the screen
        painter->setPen(QPen(line, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush(Qt::NoBrush);
        const qreal x = std::floor(box.center().x()) + 0.5, y = std::floor(box.center().y()) + 0.5;
        switch (type()) {
        case DecorationButtonType::Close:
            painter->drawLine(QPointF(x - 5, y - 5), QPointF(x + 5, y + 5));
            painter->drawLine(QPointF(x - 5, y + 5), QPointF(x + 5, y - 5));
            break;
        case DecorationButtonType::Maximize:
            if (frame->full()) {
                painter->drawRoundedRect(QRectF(x - 5, y - 3, 8, 8), 1.6, 1.6);
                QPainterPath back(QPointF(x - 2.6, y - 5));
                back.lineTo(x + 3, y - 5);
                back.quadTo(x + 5, y - 5, x + 5, y - 3);
                back.lineTo(x + 5, y + 2.6);
                painter->drawPath(back);
            } else {
                painter->drawRoundedRect(QRectF(x - 5, y - 5, 10, 10), 1.6, 1.6);
            }
            break;
        case DecorationButtonType::Minimize:
            painter->drawLine(QPointF(x - 5, y), QPointF(x + 5, y));
            break;
        case DecorationButtonType::ApplicationMenu:
            for (int i = -1; i <= 1; ++i) painter->drawLine(QPointF(x - 5, y + 4 * i), QPointF(x + 5, y + 4 * i));
            break;
        case DecorationButtonType::KeepAbove:
        case DecorationButtonType::KeepBelow:
        case DecorationButtonType::Shade: {
            const qreal d = type() == DecorationButtonType::KeepBelow || (type() == DecorationButtonType::Shade && isChecked()) ? -1 : 1;
            painter->drawPolyline(QPolygonF({QPointF(x - 5, y + 2.5 * d), QPointF(x, y - 2.5 * d), QPointF(x + 5, y + 2.5 * d)}));
            if (isChecked()) painter->drawLine(QPointF(x - 5, y + 5.5), QPointF(x + 5, y + 5.5));
            break;
        }
        case DecorationButtonType::OnAllDesktops:
            if (isChecked()) painter->setBrush(line);
            painter->drawEllipse(QPointF(x, y), 3.5, 3.5);
            break;
        case DecorationButtonType::ContextHelp: {
            QFont font = painter->font();
            font.setPixelSize(14);
            painter->setFont(font);
            painter->drawText(box, Qt::AlignCenter, QStringLiteral("?"));
            break;
        }
        default:
            break;
        }
        painter->restore();
    }

private:
    QVariantAnimation m_fade;
    QTimer m_rest;
    qreal m_hover = 0;
};

bool Frame::init()
{
    const auto s = settings();
    const auto w = window();
    m_left = new DecorationButtonGroup(DecorationButtonGroup::Position::Left, this, &Button::create);
    m_right = new DecorationButtonGroup(DecorationButtonGroup::Position::Right, this, &Button::create);
    m_left->setSpacing(0);
    m_right->setSpacing(0);

    connect(w, &DecoratedWindow::widthChanged, this, &Frame::layout);
    connect(w, &DecoratedWindow::maximizedChanged, this, &Frame::refresh);
    connect(w, &DecoratedWindow::activeChanged, this, &Frame::refresh);
    connect(w, &DecoratedWindow::paletteChanged, this, &Frame::refresh);
    connect(w, &DecoratedWindow::captionChanged, this, [this] { update(titleBar()); });
    connect(s.get(), &DecorationSettings::reconfigured, this, &Frame::refresh);
    connect(s.get(), &DecorationSettings::fontChanged, this, [this] { update(titleBar()); });
    connect(s.get(), &DecorationSettings::decorationButtonsLeftChanged, this, &Frame::layout, Qt::QueuedConnection);
    connect(s.get(), &DecorationSettings::decorationButtonsRightChanged, this, &Frame::layout, Qt::QueuedConnection);
    for (auto group : {m_left, m_right}) connect(group, &DecorationButtonGroup::geometryChanged, this, [this] { update(titleBar()); });

    // every window shares the same two pictures
    m_active = s_active.lock();
    if (!m_active) s_active = m_active = makeShadow(0.42);
    m_resting = s_resting.lock();
    if (!m_resting) s_resting = m_resting = makeShadow(0.22);
    refresh();
    return true;
}

void Frame::refresh()
{
    setBorders(QMarginsF(0, Height, 0, 0));
    // no visible border, but a few pixels outside the window still catch the mouse for resizing
    const qreal grip = full() ? 0 : 8;
    setResizeOnlyBorders(QMarginsF(grip, 0, grip, grip));
    setOpaque(full());
    if (full()) {
        setBorderRadius(BorderRadius());
        setBorderOutline(BorderOutline());
    } else {
        setBorderRadius(BorderRadius(0, 0, Radius, Radius));
        QColor line = mix(paper(), ink(), window()->isActive() ? 0.24 : 0.16);
        setBorderOutline(BorderOutline(1, line, BorderRadius(Radius)));
    }
    setShadow(window()->isActive() ? m_active : m_resting);
    layout();
}

void Frame::layout()
{
    setTitleBar(QRectF(0, 0, size().width(), Height));
    m_left->setPos(QPointF(0, 0));
    m_right->setPos(QPointF(size().width() - m_right->geometry().width(), 0));
    update();
}

void Frame::paint(QPainter *painter, const QRectF &)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->fillPath(outline(), paper());

    const qreal from = m_left->buttons().isEmpty() ? 12 : m_left->geometry().right() + 2;
    const qreal to = m_right->geometry().left() - 8;
    if (to > from) {
        painter->setFont(settings()->font());
        painter->setPen(ink());
        const QRectF room(from, 0, to - from, Height);
        const QString text = painter->fontMetrics().elidedText(title(), Qt::ElideMiddle, int(room.width()));
        painter->drawText(room, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, text);
    }
    m_left->paint(painter, rect());
    m_right->paint(painter, rect());
    painter->restore();
}

K_PLUGIN_FACTORY_WITH_JSON(WindiFrameFactory, "frame.json", registerPlugin<Frame>();)

#include "frame.moc"
