#pragma once

#include <QString>

class QHeaderView;
class QPainter;
class QRect;
class QTableView;

// The server list of the Shadowlos theme: rows, header, row numbers and the tariff strip
// drawn as the design library's table. While another theme is on, everything here stands
// back and upstream's painting shows.
//
// The list is upstream's ProfilesTableView; its header classes call the three hooks below
// (listed in FORK.md).
namespace Shadowlos::Table {
    // Once, from Chrome::Install: the row painter, the rounded corners and the thin scroll bar.
    void Install(QTableView *table);

    // On every view or theme change. simple: Обычный's big rows; else Продвинутый's dense ones.
    void Apply(QTableView *table, bool simple);

    // Sets the column widths the design gives this viewport width. False while another
    // theme is on: the caller then fits the columns its own way.
    bool FitColumns(QTableView *table);

    // Hook, ProfilesTableFilterHeader::paintSection: draws the section and returns true.
    bool PaintHeaderSection(const QHeaderView *header, QPainter *painter, const QRect &rect, int logicalIndex);
    // Hook, ProfilesTableFilterHeader::sizeHint: the title row's height, 0 for upstream's own.
    int HeaderRowHeight(const QHeaderView *header);
    // Hook, ProfilesTableFilterHeader::adjustPositions: how far a filter field stands in from
    // its section's left edge (the first column also holds the row number).
    int FilterInset(const QHeaderView *header, int logicalIndex);

    // The tariff strip (SubscriptionInfoCard) in the theme's look.
    QString StripSheet();
}
