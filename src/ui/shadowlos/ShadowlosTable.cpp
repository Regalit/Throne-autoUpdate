#include "include/ui/shadowlos/ShadowlosTable.hpp"
#include "include/ui/shadowlos/ShadowlosChrome.hpp"
#include "include/ui/shadowlos/ShadowlosLook.hpp"

#include "include/database/DatabaseManager.h"
#include "include/database/SettingsRepo.h"
#include "include/database/entities/Profile.h"
#include "include/ui/utils/ProfilesTableModel.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QEvent>
#include <QFontMetrics>
#include <QHash>
#include <QHeaderView>
#include <QHelpEvent>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTimer>
#include <QToolTip>
#include <QVector>
#include <algorithm>

// File-local code lives in a uniquely named namespace: Windows builds are unity builds,
// where an anonymous namespace is shared with the other files of the batch.
namespace Shadowlos::TableImpl {
    using namespace Shadowlos::Look;

    QString translate(const char *text) {
        return QCoreApplication::translate("ShadowlosChrome", text);
    }

    // The sizes of one view: Обычный's big rows or Продвинутый's dense ones.
    struct Sizes {
        int row;      // row pitch, its 1 px separator included
        int head;     // the header's title row
        int text;     // names, latency
        int minor;    // speeds, traffic
        int number;   // row numbers
        int title;    // column titles
        int flag;     // the server's flag
        int exitFlag; // the exit country's flag
        int flagGap;
        int arrow;
        int check;
        int latency;  // least width of the latency, so the speeds line up
    };
    constexpr Sizes kBig{64, 40, 16, 15, 13, 13, 24, 20, 12, 14, 20, 58};
    constexpr Sizes kDense{28, 32, 13, 12, 12, 12, 16, 16, 8, 12, 16, 46};

    constexpr int kCellGap = 12;     // air between a cell's content and the next column
    constexpr int kPieceGap = 8;     // between the parts of a result
    constexpr int kCorner = 20;      // the card's corner radius
    constexpr int kBarWidth = 14;    // the scroll bar's hit strip; its thumb is 4 px
    constexpr int kWideFrom = 1476;  // the list's width from which the roomy column widths apply

    class Dress;

    struct State {
        QPointer<QTableView> table;
        QPointer<Dress> dress;
        bool simple = true;
        int lead = 48;  // the row number's part of the first column
        int trail = 16; // air after the last service column
    };

    State &state() {
        static State s;
        return s;
    }

    const Sizes &sizes() {
        return state().simple ? kBig : kDense;
    }

    bool themedHeader(const QHeaderView *header) {
        const State &s = state();
        return header != nullptr && s.table != nullptr && s.table->horizontalHeader() == header &&
               Shadowlos::Chrome::ThemeActive();
    }

    // The first column on screen: it also holds the row number.
    int firstColumn(const QHeaderView *header) {
        for (int visual = 0; visual < header->count(); ++visual) {
            const int logical = header->logicalIndex(visual);
            if (!header->isSectionHidden(logical)) return logical;
        }
        return -1;
    }

    bool isRunningRow(const QModelIndex &index) {
        // Dev screenshots (SHADOWLOS_UI_DEMO=on): the first row, without a connection.
        static const bool demo = Shadowlos::Chrome::UiDemo().split(QLatin1Char(',')).contains(QLatin1String("on"));
        if (demo) return index.row() == 0;
        if (Configs::dataManager == nullptr || !Configs::dataManager->settingsRepo) return false;
        const int started = Configs::dataManager->settingsRepo->started_id;
        if (started < 0) return false;
        const QVariant id = index.data(ProfilesTableModel::ProfileIdRole);
        return id.isValid() && id.toInt() == started;
    }

    // ------------------------------------------------------------ cell contents

    // A cell is a line of pieces: flags, words, arrows and gaps, left to right.
    struct Piece {
        enum Kind { Text, Flag, ArrowUp, ArrowDown, Gap };
        Kind kind = Gap;
        QString text;  // Text: the words. Flag: the ISO code.
        QFont font;
        QRgb rgb = T2;
        int width = 0; // Gap, Flag and arrows: the box. Text: its least width.
    };
    using Pieces = QVector<Piece>;

    Piece gap(int width) {
        Piece p;
        p.width = width;
        return p;
    }

    Piece words(const QString &text, const QFont &font, QRgb rgb, int leastWidth = 0) {
        Piece p;
        p.kind = Piece::Text;
        p.text = text;
        p.font = font;
        p.rgb = rgb;
        p.width = leastWidth;
        return p;
    }

    Piece flagPiece(const QString &iso, int size) {
        Piece p;
        p.kind = Piece::Flag;
        p.text = iso;
        p.width = size;
        return p;
    }

    Piece arrow(bool up, int size) {
        Piece p;
        p.kind = up ? Piece::ArrowUp : Piece::ArrowDown;
        p.width = size;
        return p;
    }

    int pieceWidth(const Piece &piece) {
        if (piece.kind != Piece::Text) return piece.width;
        return std::max(piece.width, QFontMetrics(piece.font).horizontalAdvance(piece.text));
    }

    int piecesWidth(const Pieces &pieces) {
        int width = 0;
        for (const Piece &piece : pieces) width += pieceWidth(piece);
        return width;
    }

    // Draws the line from x, centred in `row`, up to `right`. Words that do not fit end in «…»
    // and nothing follows them.
    void paintPieces(QPainter *painter, const Pieces &pieces, int x, const QRect &row, int right) {
        const qreal centerY = row.top() + row.height() / 2.0;
        const qreal ratio = painter->device() != nullptr ? painter->device()->devicePixelRatioF() : 1.0;
        for (const Piece &piece : pieces) {
            if (x >= right) return;
            const int width = pieceWidth(piece);
            switch (piece.kind) {
                case Piece::Gap:
                    break;
                case Piece::Flag: {
                    if (x + width > right) return;
                    const QPixmap pixmap = flag(piece.text, width, ratio);
                    if (!pixmap.isNull()) {
                        const QSizeF shown = pixmap.deviceIndependentSize();
                        painter->drawPixmap(QPointF(x + (width - shown.width()) / 2.0, centerY - shown.height() / 2.0), pixmap);
                    }
                    break;
                }
                case Piece::ArrowUp:
                case Piece::ArrowDown:
                    if (x + width > right) return;
                    drawArrow(painter, piece.kind == Piece::ArrowUp, x, centerY, width, color(piece.rgb));
                    break;
                case Piece::Text: {
                    const QFontMetrics metrics(piece.font);
                    const bool cut = x + metrics.horizontalAdvance(piece.text) > right;
                    const QString shown = cut ? metrics.elidedText(piece.text, Qt::ElideRight, right - x) : piece.text;
                    painter->setFont(piece.font);
                    painter->setPen(color(piece.rgb));
                    painter->drawText(QRect(x, row.top(), right - x, row.height()),
                                      int(Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine), shown);
                    if (cut) return;
                    break;
                }
            }
            x += width;
        }
    }

    // What the pieces say in words, for the hint of a cell that was cut.
    QString piecesText(const Pieces &pieces) {
        QString text;
        for (const Piece &piece : pieces) {
            switch (piece.kind) {
                case Piece::Text: text += piece.text; break;
                case Piece::ArrowUp: text += QStringLiteral("↑ "); break;
                case Piece::ArrowDown: text += QStringLiteral("↓ "); break;
                case Piece::Gap:
                    if (piece.width >= 6 && !text.isEmpty() && !text.endsWith(QLatin1Char(' '))) text += QLatin1Char(' ');
                    break;
                case Piece::Flag: break;
            }
        }
        return text.simplified();
    }

    Pieces namePieces(const QModelIndex &index, const Sizes &z, bool running) {
        QString name = index.data(Qt::DisplayRole).toString();
        const QString iso = takeFlag(&name);
        Pieces pieces;
        if (!iso.isEmpty()) pieces << flagPiece(iso, z.flag) << gap(z.flagGap);
        pieces << words(name, font(z.text, running ? 500 : 400), running ? Accent : T1);
        return pieces;
    }

    // The exit address joins the line only when asked for: it shows when the column has room.
    Pieces resultPieces(const QModelIndex &index, const Sizes &z, bool withAddress) {
        Pieces pieces;
        const QVariant latency = index.data(ProfilesTableModel::CheckLatencyRole);
        if (!latency.isValid()) {
            // «нет ответа», «недоступно», «Подключение успешно», or nothing before the first check.
            const QString text = index.data(Qt::DisplayRole).toString().trimmed();
            const bool connectOnly = index.data(Qt::ForegroundRole).value<QColor>() == QColor(Qt::darkCyan);
            if (!text.isEmpty()) pieces << words(text, font(z.text), connectOnly ? Accent : T2);
            return pieces;
        }

        const QString iso = index.data(ProfilesTableModel::ExitCountryRole).toString();
        if (!flag(iso, z.exitFlag, 1.0).isNull()) pieces << flagPiece(iso, z.exitFlag) << gap(kPieceGap);
        pieces << words(translate("%1 ms").arg(latency.toInt()), font(z.text, 400, true),
                        index.data(ProfilesTableModel::CheckOkRole).toBool() ? Green : Yellow, z.latency);

        QString down, downUnit, up, upUnit;
        const bool hasDown = speedParts(index.data(ProfilesTableModel::DownSpeedRole).toString(), &down, &downUnit);
        const bool hasUp = speedParts(index.data(ProfilesTableModel::UpSpeedRole).toString(), &up, &upUnit);
        const QFont minor = font(z.minor, 400, true);
        if (hasDown || hasUp) pieces << gap(kPieceGap);
        if (hasDown) {
            // One unit for both speeds reads «↓ 74,1 ↑ 30,9 Мбит/с».
            const bool shared = hasUp && downUnit == upUnit;
            pieces << arrow(false, z.arrow) << gap(3) << words(down, minor, T2);
            if (!shared) pieces << gap(6) << words(downUnit, minor, T2);
            if (hasUp) pieces << gap(11);
        }
        if (hasUp) pieces << arrow(true, z.arrow) << gap(3) << words(up, minor, T2) << gap(6) << words(upUnit, minor, T2);

        if (withAddress) {
            const QString address = index.data(ProfilesTableModel::ExitIpRole).toString();
            if (!address.isEmpty()) pieces << gap(kCellGap) << words(address, minor, T2);
        }
        return pieces;
    }

    Pieces trafficPieces(const QModelIndex &index, const Sizes &z) {
        const qint64 up = index.data(ProfilesTableModel::TrafficUpRole).toLongLong();
        const qint64 down = index.data(ProfilesTableModel::TrafficDownRole).toLongLong();
        Pieces pieces;
        if (up + down <= 0) return pieces;
        const QFont minor = font(z.minor, 400, true);
        pieces << arrow(true, z.arrow) << gap(3) << words(sizeText(up), minor, T2) << gap(12)
               << arrow(false, z.arrow) << gap(3) << words(sizeText(down), minor, T2);
        return pieces;
    }

    // The words of a plain cell (type, address).
    Pieces plainPieces(const QModelIndex &index, const Sizes &z) {
        Pieces pieces;
        const QString text = index.data(Qt::DisplayRole).toString();
        if (!text.isEmpty()) pieces << words(text, font(z.text), T2);
        return pieces;
    }

    // ------------------------------------------------------------- row painter

    class RowDelegate final : public QStyledItemDelegate {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;

        void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            if (!Shadowlos::Chrome::ThemeActive()) {
                QStyledItemDelegate::paint(painter, option, index);
                return;
            }
            const Sizes &z = sizes();
            const QRect cell = option.rect;
            const int column = index.column();
            const bool running = isRunningRow(index);
            const bool selected = option.state.testFlag(QStyle::State_Selected);

            painter->save();
            painter->setClipRect(cell, Qt::IntersectClip);
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
            // Every cell is filled, so nothing the style draws under a row (hover, alternate
            // colours) shows through.
            painter->fillRect(cell, color(running ? Tint : selected ? S3 : S1));
            painter->fillRect(QRect(cell.left(), cell.bottom(), cell.width(), 1), color(Line));

            QRect row = cell.adjusted(0, 0, 0, -1);
            if (column == leadColumn(option)) {
                paintNumber(painter, QRect(row.left(), row.top(), state().lead, row.height()), index.row(), running, z);
                row.setLeft(row.left() + state().lead);
            }
            if (ProfilesTableModel::isServiceColumn(column)) {
                paintDot(painter, row, index);
            } else {
                const int right = row.right() + 1 - kCellGap;
                paintPieces(painter, cellPieces(index, z, running, right - row.left()), row.left(), row, right);
            }
            painter->restore();
        }

        // A cell that was cut tells the rest in the standard hint.
        bool helpEvent(QHelpEvent *event, QAbstractItemView *view, const QStyleOptionViewItem &option,
                       const QModelIndex &index) override {
            if (event == nullptr || view == nullptr || event->type() != QEvent::ToolTip || !index.isValid() ||
                ProfilesTableModel::isServiceColumn(index.column()) || !Shadowlos::Chrome::ThemeActive()) {
                return QStyledItemDelegate::helpEvent(event, view, option, index);
            }
            const Sizes &z = sizes();
            int room = option.rect.width() - kCellGap;
            if (index.column() == leadColumn(option)) room -= state().lead;
            const bool result = index.column() == ProfilesTableModel::ColTestResult;
            const Pieces full = result ? resultPieces(index, z, true) : cellPieces(index, z, false, room);
            const QString text = piecesWidth(full) > room ? piecesText(full) : QString();
            if (text.isEmpty()) {
                QToolTip::hideText();
                event->ignore();
            } else {
                QToolTip::showText(event->globalPos(), text, view->viewport(), option.rect);
            }
            return true;
        }

    protected:
        // Other themes: upstream's painting, with the simple view's bigger rows. Set here, not
        // in a sheet: a re-polish does not re-apply a sheet font to a view that is already shown.
        void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override {
            QStyledItemDelegate::initStyleOption(option, index);
            option->font.setPixelSize(state().simple ? 17 : 12);
        }

    private:
        static int leadColumn(const QStyleOptionViewItem &option) {
            const auto *view = qobject_cast<const QTableView *>(option.widget);
            return view != nullptr ? firstColumn(view->horizontalHeader()) : -1;
        }

        static Pieces cellPieces(const QModelIndex &index, const Sizes &z, bool running, int room) {
            switch (index.column()) {
                case ProfilesTableModel::ColName: return namePieces(index, z, running);
                case ProfilesTableModel::ColTraffic: return trafficPieces(index, z);
                case ProfilesTableModel::ColTestResult: {
                    // The exit address, when the whole line with it still fits.
                    Pieces withAddress = resultPieces(index, z, true);
                    if (piecesWidth(withAddress) <= room) return withAddress;
                    return resultPieces(index, z, false);
                }
                default: return plainPieces(index, z);
            }
        }

        static void paintNumber(QPainter *painter, const QRect &box, int row, bool running, const Sizes &z) {
            if (running) {
                drawCheck(painter, QRectF(box), z.check, color(Accent));
                return;
            }
            painter->setFont(font(z.number, 400, true));
            painter->setPen(color(T2));
            painter->drawText(box, int(Qt::AlignCenter | Qt::TextSingleLine), QString::number(row + 1));
        }

        // One service of the «светофор»: a 7 px dot. A server that was never checked has none;
        // a checked one without an answer for this service has a grey one.
        static void paintDot(QPainter *painter, const QRect &row, const QModelIndex &index) {
            if (!index.data(ProfilesTableModel::ServerCheckedRole).toBool()) return;
            QRgb rgb = Disabled;
            switch (static_cast<Configs::ServiceState>(index.data(ProfilesTableModel::ServiceStateRole).toInt())) {
                case Configs::ServiceState::Opens: rgb = Green5; break;
                case Configs::ServiceState::Slow: rgb = Yellow; break;
                case Configs::ServiceState::Fails: rgb = Red; break;
                default: break;
            }
            const int box = index.column() == ProfilesTableModel::ColServiceLast ? row.width() - state().trail : row.width();
            painter->setPen(Qt::NoPen);
            painter->setBrush(color(rgb));
            painter->drawEllipse(QPointF(row.left() + box / 2.0, row.top() + row.height() / 2.0), 3.5, 3.5);
        }
    };

    // ----------------------------------------------- corners and the scroll bar

    // The card's rounded corner over the list's square children: paints what lies outside
    // the arc in the window's colour.
    class CornerCover final : public QWidget {
    public:
        CornerCover(QWidget *parent, Qt::Corner corner) : QWidget(parent), m_corner(corner) {
            setAttribute(Qt::WA_TransparentForMouseEvents);
            setAttribute(Qt::WA_NoSystemBackground);
            setFixedSize(kCorner, kCorner);
            hide();
        }

    protected:
        void paintEvent(QPaintEvent *) override {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing, true);
            const bool left = m_corner == Qt::TopLeftCorner || m_corner == Qt::BottomLeftCorner;
            const bool top = m_corner == Qt::TopLeftCorner || m_corner == Qt::TopRightCorner;
            QPainterPath outside;
            outside.addRect(rect());
            QPainterPath inside;
            inside.addEllipse(QPointF(left ? kCorner : 0, top ? kCorner : 0), kCorner, kCorner);
            painter.fillPath(outside.subtracted(inside), window()->palette().color(QPalette::Window));
        }

    private:
        Qt::Corner m_corner;
    };

    // The list's corners and its scroll bar. The library's bar is a thin thumb over the rows'
    // right edge; a stock one would take a strip off the list and shift the columns whenever
    // it appears. So the view's own bar is switched off and this one mirrors it.
    class Dress final : public QObject {
    public:
        explicit Dress(QTableView *table) : QObject(table), m_table(table) {
            m_bar = new QScrollBar(Qt::Vertical, table);
            m_bar->setObjectName(QStringLiteral("slTableScroll"));
            m_bar->setCursor(Qt::ArrowCursor);
            m_bar->hide();
            m_corners[0] = new CornerCover(table, Qt::TopLeftCorner);
            m_corners[1] = new CornerCover(table, Qt::TopRightCorner);
            m_corners[2] = new CornerCover(table, Qt::BottomLeftCorner);
            m_corners[3] = new CornerCover(table, Qt::BottomRightCorner);
            table->installEventFilter(this);

            QScrollBar *own = table->verticalScrollBar();
            QObject::connect(own, &QScrollBar::rangeChanged, this, [this] { sync(); });
            QObject::connect(own, &QScrollBar::valueChanged, this, [this](int value) {
                if (m_bar->value() != value) m_bar->setValue(value);
            });
            QObject::connect(m_bar, &QScrollBar::valueChanged, own, [own](int value) {
                if (own->value() != value) own->setValue(value);
            });
            // The header's height changes with the tariff strip and the filter row.
            QObject::connect(table->horizontalHeader(), &QHeaderView::geometriesChanged, this,
                             [this] { QTimer::singleShot(0, this, [this] { place(); }); });
        }

        void apply(bool themed) {
            m_themed = themed;
            m_table->setVerticalScrollBarPolicy(themed ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
            place();
        }

    protected:
        bool eventFilter(QObject *, QEvent *event) override {
            if (event->type() == QEvent::Resize || event->type() == QEvent::Show) place();
            return false;
        }

    private:
        void place() {
            const int w = m_table->width(), h = m_table->height();
            const QPoint at[4] = {{0, 0}, {w - kCorner, 0}, {0, h - kCorner}, {w - kCorner, h - kCorner}};
            sync();
            for (int i = 0; i < 4; ++i) {
                m_corners[i]->setVisible(m_themed);
                m_corners[i]->move(at[i]);
                m_corners[i]->raise();
            }
        }

        void sync() {
            QScrollBar *own = m_table->verticalScrollBar();
            const bool needed = m_themed && own->maximum() > own->minimum();
            m_bar->setVisible(needed);
            if (!needed) return;
            m_bar->setRange(own->minimum(), own->maximum());
            m_bar->setPageStep(own->pageStep());
            m_bar->setSingleStep(own->singleStep());
            m_bar->setValue(own->value());
            const QHeaderView *header = m_table->horizontalHeader();
            const int top = header->isVisible() ? header->height() : 0;
            m_bar->setGeometry(m_table->width() - kBarWidth, top, kBarWidth, std::max(0, m_table->height() - top));
            m_bar->raise();
            for (CornerCover *corner : m_corners) corner->raise();
        }

        QTableView *m_table;
        QScrollBar *m_bar = nullptr;
        CornerCover *m_corners[4] = {};
        bool m_themed = false;
    };

    // ------------------------------------------------------------------ header

    const QIcon &serviceIcon(const QString &service) {
        static QHash<QString, QIcon> icons;
        auto it = icons.find(service);
        if (it == icons.end())
            it = icons.insert(service, QIcon(QStringLiteral(":/shadowlos/icons/svc-%1.png").arg(service.toLower())));
        return it.value();
    }

    // A small chevron for the sorted column: down for ascending, as upstream's sheet had it.
    void drawSortMark(QPainter *painter, qreal x, qreal centerY, bool down, const QColor &tone) {
        QPainterPath path;
        const qreal dy = down ? 1.5 : -1.5;
        path.moveTo(x, centerY - dy);
        path.lineTo(x + 3, centerY + dy);
        path.lineTo(x + 6, centerY - dy);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(tone, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPath(path);
        painter->restore();
    }

    // «Трафик» stands before the services in the library's table; upstream's order has it last.
    // Only the picture moves: logical indexes, saved widths and sorting stay as they are.
    void orderColumns(QHeaderView *header, bool themed) {
        if (header->count() < ProfilesTableModel::ColumnCount) return;
        const int from = header->visualIndex(ProfilesTableModel::ColTraffic);
        const int to = themed ? int(ProfilesTableModel::ColServiceFirst) : int(ProfilesTableModel::ColTraffic);
        if (from != to) header->moveSection(from, to);
    }

    // The room an exit address takes in the result column, 0 when no row on screen has one.
    int addressRoom(const QTableView *table, const Sizes &z) {
        const QAbstractItemModel *model = table->model();
        if (model == nullptr) return 0;
        const int first = std::max(0, table->rowAt(0));
        const int last = std::min(model->rowCount() - 1, first + 40);
        const QFontMetrics metrics(font(z.minor, 400, true));
        int widest = 0;
        for (int row = first; row <= last; ++row) {
            const QString address = model->index(row, ProfilesTableModel::ColTestResult).data(ProfilesTableModel::ExitIpRole).toString();
            if (!address.isEmpty()) widest = std::max(widest, metrics.horizontalAdvance(address));
        }
        return widest > 0 ? widest + kCellGap : 0;
    }

} // namespace Shadowlos::TableImpl

namespace Shadowlos::Table {
    using namespace Shadowlos::TableImpl;
    using Shadowlos::Look::color;

    void Install(QTableView *table) {
        State &s = state();
        s.table = table;
        table->setItemDelegate(new RowDelegate(table));
        table->setShowGrid(false);
        s.dress = new Dress(table);
    }

    void Apply(QTableView *table, bool simple) {
        State &s = state();
        s.table = table;
        s.simple = simple;
        const bool themed = Shadowlos::Chrome::ThemeActive();
        QHeaderView *header = table->horizontalHeader();
        orderColumns(header, themed);
        // The row number is drawn in the first column, so the tariff strip and the header run
        // the card's whole width.
        table->verticalHeader()->setVisible(!themed);
        table->setAlternatingRowColors(!themed);
        if (themed) header->setMinimumSectionSize(20);
        if (s.dress) s.dress->apply(themed);
        // The header's title row has another height in each view.
        QMetaObject::invokeMethod(header, "geometriesChanged");
        header->viewport()->update();
        table->viewport()->update();
    }

    bool FitColumns(QTableView *table) {
        if (!Shadowlos::Chrome::ThemeActive()) return false;
        State &s = state();
        QHeaderView *header = table->horizontalHeader();
        if (header->count() < ProfilesTableModel::ColumnCount) return true;
        orderColumns(header, true);
        const int viewport = table->viewport()->width();
        if (viewport <= 0) return true;

        const bool simple = s.simple;
        const Sizes &z = sizes();
        const bool wide = viewport >= kWideFrom;
        const int services = ProfilesTableModel::ColServiceLast - ProfilesTableModel::ColServiceFirst + 1;

        // The design's widths, and how far each column may narrow in a small window.
        struct Slot {
            int width;
            int least;
        };
        Slot type{0, 0}, address{0, 0}, name{0, 0}, result{0, 0};
        int lead = 0;
        if (simple) {
            lead = wide ? 48 : 44;
            name = {wide ? 280 : 236, 170};
            result = {wide ? 400 : 292, 252};
        } else {
            lead = 40;
            type = {110, 72};
            address = {170, 96};
            name = {190, 130};
            result = {280, 216};
        }
        Slot pitch{56, simple ? 40 : 30};
        const int trail = 16;
        // «Трафик» keeps what «↑ 999,9 МБ ↓ 99,99 ГБ» takes and gets the room that is left.
        const QFontMetrics minor(Shadowlos::Look::font(z.minor, 400, true));
        int traffic = 2 * (z.arrow + 3) + 12 + kCellGap + minor.horizontalAdvance(Shadowlos::Look::sizeText(1048471142)) +
                      minor.horizontalAdvance(Shadowlos::Look::sizeText(107363483484));

        int deficit = lead + type.width + address.width + name.width + result.width + traffic + services * pitch.width + trail - viewport;
        const auto narrow = [&deficit](Slot &slot, int count = 1) {
            if (deficit <= 0) return;
            const int give = std::min(slot.width - slot.least, (deficit + count - 1) / count);
            slot.width -= give;
            deficit -= give * count;
        };
        narrow(pitch, services);
        narrow(address);
        narrow(type);
        narrow(result);
        narrow(name);
        if (deficit > 0) {
            traffic = std::max(60, traffic - deficit);
        } else {
            int spare = -deficit;
            // The exit address joins the result when the window has room for it.
            const int room = addressRoom(table, z);
            if (room > 0 && room <= spare) {
                result.width += room;
                spare -= room;
            }
            traffic += spare;
        }

        const auto setWidth = [header](int column, int width) {
            if (header->sectionSize(column) == width) return;
            header->setSectionResizeMode(column, QHeaderView::Interactive);
            header->resizeSection(column, width);
        };
        s.lead = lead;
        s.trail = trail;
        if (simple) {
            setWidth(ProfilesTableModel::ColName, lead + name.width);
        } else {
            setWidth(ProfilesTableModel::ColType, lead + type.width);
            setWidth(ProfilesTableModel::ColAddress, address.width);
            setWidth(ProfilesTableModel::ColName, name.width);
        }
        setWidth(ProfilesTableModel::ColTestResult, result.width);
        setWidth(ProfilesTableModel::ColTraffic, traffic);
        for (int column = ProfilesTableModel::ColServiceFirst; column <= ProfilesTableModel::ColServiceLast; ++column)
            setWidth(column, pitch.width + (column == ProfilesTableModel::ColServiceLast ? trail : 0));
        // The columns fill the list exactly; a sideways bar would only flash while the window resizes.
        table->setHorizontalScrollBarPolicy(header->length() <= viewport ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
        header->viewport()->update();
        table->viewport()->update();
        return true;
    }

    bool PaintHeaderSection(const QHeaderView *header, QPainter *painter, const QRect &rect, int logicalIndex) {
        if (!themedHeader(header) || painter == nullptr) return false;
        const Sizes &z = sizes();
        const State &s = state();

        painter->save();
        painter->setClipRect(rect, Qt::IntersectClip);
        painter->fillRect(rect, color(Shadowlos::Look::S1));
        painter->fillRect(QRect(rect.left(), rect.bottom(), rect.width(), 1), color(Shadowlos::Look::Line));
        // With the filter fields shown the section is taller: the titles keep the top row.
        const QRect row(rect.left(), rect.top(), rect.width(), std::min(z.head, rect.height()) - 1);
        const qreal centerY = row.top() + row.height() / 2.0;
        const bool sorted = header->isSortIndicatorShown() && header->sortIndicatorSection() == logicalIndex;
        const bool down = header->sortIndicatorOrder() == Qt::AscendingOrder;
        const QWidget *viewport = header->viewport();
        const bool hover = viewport->underMouse() &&
                           header->logicalIndexAt(viewport->mapFromGlobal(QCursor::pos())) == logicalIndex;
        const QColor tone = color(hover ? Shadowlos::Look::T1 : Shadowlos::Look::T2);

        if (ProfilesTableModel::isServiceColumn(logicalIndex)) {
            // Only the service's icon; its name is the standard hint (the model's ToolTipRole).
            const int box = logicalIndex == ProfilesTableModel::ColServiceLast ? row.width() - s.trail : row.width();
            const QString service = Configs::kCheckServices.value(logicalIndex - ProfilesTableModel::ColServiceFirst);
            const qreal ratio = painter->device() != nullptr ? painter->device()->devicePixelRatioF() : 1.0;
            const QPixmap pixmap = serviceIcon(service).pixmap(QSize(16, 16), ratio);
            const qreal left = row.left() + (box - 16) / 2.0;
            painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
            if (!pixmap.isNull()) painter->drawPixmap(QPointF(left, centerY - 8.0), pixmap);
            if (sorted) drawSortMark(painter, left + 18, centerY, down, tone);
        } else {
            const QFont titleFont = Shadowlos::Look::font(z.title, 500);
            int x = row.left();
            painter->setFont(titleFont);
            if (logicalIndex == firstColumn(header)) {
                painter->setPen(color(Shadowlos::Look::T2));
                painter->drawText(QRect(x, row.top(), s.lead, row.height()), int(Qt::AlignCenter | Qt::TextSingleLine),
                                  QStringLiteral("№"));
                x += s.lead;
            }
            const QAbstractItemModel *model = header->model();
            const QString title = model != nullptr ? model->headerData(logicalIndex, Qt::Horizontal, Qt::DisplayRole).toString() : QString();
            const int right = row.right() + 1 - kCellGap - (sorted ? 10 : 0);
            const QFontMetrics metrics(titleFont);
            const QString shown = metrics.elidedText(title, Qt::ElideRight, std::max(0, right - x));
            painter->setPen(tone);
            painter->drawText(QRect(x, row.top(), std::max(0, right - x), row.height()),
                              int(Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine), shown);
            if (sorted) drawSortMark(painter, x + metrics.horizontalAdvance(shown) + 4, centerY, down, tone);
        }
        painter->restore();
        return true;
    }

    int HeaderRowHeight(const QHeaderView *header) {
        return themedHeader(header) ? sizes().head : 0;
    }

    int FilterInset(const QHeaderView *header, int logicalIndex) {
        return themedHeader(header) && logicalIndex == firstColumn(header) ? state().lead : 0;
    }

    QString StripSheet() {
        // 40 px high with its 1 px line; the bar is the library's ProgressBar (10 px track,
        // 6 px fill). The card's own sheet, so the theme's sheet does not reach these names.
        return QStringLiteral(
            "QFrame#SubscriptionInfoCard { background-color: #121519; border: none; border-bottom: 1px solid #23282F; border-radius: 0px; }"
            "QLabel { background: transparent; padding: 0px; color: #EFF2F5; font-size: 13px; font-weight: 500; }"
            "QLabel[colorRole=\"muted\"] { color: #8792A1; font-weight: 400; }"
            "QLabel[colorRole=\"danger\"] { color: #FF6B72; font-weight: 400; }"
            "QFrame#subDivider { background: transparent; border: none; }"
            "QProgressBar#subQuotaBar { background-color: #0A0B0D; border: none; border-radius: 5px; padding: 2px;"
            " min-height: 6px; max-height: 6px; }"
            "QProgressBar#subQuotaBar::chunk { border-radius: 3px;"
            " background-color: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #278B49, stop:1 #66D68B); }"
            "QProgressBar#subQuotaBar[level=\"danger\"]::chunk { background-color: #EC3C45; }"
            "QFrame#subExpiryBadge, QFrame#subIntervalBadge, QFrame#subAnnounceBadge { background: transparent; border: none; }"
            "QPushButton#subLink { background: transparent; border: none; border-radius: 0px; color: #EFF2F5;"
            " font-size: 13px; font-weight: 500; padding: 0px; margin-left: 16px; min-height: 0px; }"
            "QPushButton#subLink:hover { color: #FFFFFF; }");
    }

} // namespace Shadowlos::Table
