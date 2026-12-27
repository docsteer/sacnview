// Copyright 2023 Richard Thompson
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include <QAbstractTableModel>
#include <QStyledItemDelegate>

#include "sacn/streamingacn.h"

class SACNSourceTableModel : public QAbstractTableModel
{
    Q_OBJECT
public:

    // The column order in the source table
    enum SC_COLS
    {
        COL_SOLO,
        COL_ONLINE,
        COL_NAME,
        COL_CID,
        COL_UNIVERSE,
        COL_PRIO,
        COL_SYNC,
        COL_PREVIEW,
        COL_IP,
        COL_FPS,
        COL_TIME_RANGE,
        COL_TIME_SHORT,
        COL_TIME_LONG,
        COL_TIME_STATIC,
        COL_SEQ_ERR,
        COL_JUMPS,
        COL_VER,
        COL_DD,
        COL_SLOTS,
        COL_PATHWAY_SECURE,
        COL_NOTES,
        COL_END,

        // Range of columns that are updated from the SACNSource
        COL_SOURCE_UPDATE_BEGIN = COL_ONLINE,
        COL_SOURCE_UPDATE_END = COL_PATHWAY_SECURE,
    };

    static constexpr std::array<int, 4> TimingDetailColumns = {
        COL_TIME_RANGE,
        COL_TIME_SHORT,
        COL_TIME_LONG,
        COL_TIME_STATIC};

    SACNSourceTableModel(QObject * parent = nullptr);
    ~SACNSourceTableModel();

    int columnCount(const QModelIndex & parent = QModelIndex()) const override { return COL_END; }
    int rowCount(const QModelIndex & parent = QModelIndex()) const override { return static_cast<int>(m_rows.size()); }

    Qt::ItemFlags flags(const QModelIndex & index) const override;
    bool setData(const QModelIndex & index, const QVariant & value, int role = Qt::EditRole) override;
    QVariant data(const QModelIndex & index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    // Time interval summary
    Q_SLOT void setShortInterval(int millisec);
    int shortInterval() const { return static_cast<int>(m_shortInterval.count()); }
    Q_SLOT void setLongInterval(int millisec);
    int longInterval() const { return static_cast<int>(m_longInterval.count()); }
    Q_SLOT void setStaticInterval(int millisec);
    int staticInterval() const { return static_cast<int>(m_staticInterval.count()); }

    // Add a listener. Does not take ownership
    void addListener(const sACNManager::tListener & listener);
    // Stop updating
    void pause();
    // Restart updates of the existing list of sources and listeners
    void restart();
    // Clear all data and remove all listeners
    void clear();
    // Remove all Offline sources
    void clearOffline();

    // Convenience
    void resetTimeSummaryCounters();
    void resetSequenceCounters();
    void resetJumpsCounters();
    void resetCounters();
    void setSolo(const CID& cid);

Q_SIGNALS:
    void soloChanged(const CID& cid);

private Q_SLOTS:
    void sourceOnline(sACNSource * source);
    void sourceChanged(sACNSource * source);

private:

    QHash<sACNSource *, int> m_sourceToTableRow;

    enum class SourceState
    {
        Offline,
        NoDmx,
        Unstable,
        Stable
    };

    enum class SourceSecure
    {
        None,
        BadDigest,
        BadSequence,
        BadPassword,
        Yes
    };

    enum class SourcePriority
    {
        PerUniverse,
        PerAddress,
        PerAddressInvalid
    };

    struct RowData
    {
        RowData() = default;
        RowData(const sACNSource * source);

        QString name;
        CID cid;
        StreamingACNProtocolVersion protocol_version = sACNProtocolUnknown;
        QHostAddress ip;
        float fps = 0;
        unsigned int seq_err = 0;
        unsigned int jumps = 0;
        SourceState online = SourceState::Offline;
        SourceSecure security = SourceSecure::None;
        uint16_t universe = 0;
        uint16_t sync_universe = 0;
        uint16_t slot_count = 0;
        uint8_t priority = 0;
        bool preview = false;
        SourcePriority per_address = SourcePriority::PerUniverse;
        FpsCounter::Histogram histogram;

        // Cache
        mutable size_t shortCount = 0;
        mutable size_t longCount = 0;
        mutable size_t staticCount = 0;
        mutable bool countValid = false;

        void Update(const sACNSource * source);
    };

    std::vector<RowData> m_rows;
    std::vector<sACNManager::wListener> m_listeners;
    // Notes by CID as provided by SACNView user
    QMap<CID, QString> m_notes;
    CID m_soloCid;

    // Interval shorter than expected
    FpsCounter::HistogramBucket m_shortInterval = std::chrono::milliseconds(19);
    // Interval longer than expected
    FpsCounter::HistogramBucket m_longInterval = std::chrono::milliseconds(25);
    // Is either a static level or something has gone very wrong
    FpsCounter::HistogramBucket m_staticInterval = std::chrono::milliseconds(500);

    // Data
    QVariant getDisplayData(const RowData & rowData, int column) const;
    QVariant getBackgroundData(const RowData & rowData, int column) const;
    QVariant getForegroundData(const RowData & rowData, int column) const;
    QVariant getTimingSummary(const RowData & rowData, int column) const;

    void RefreshAllTimingData();
};
