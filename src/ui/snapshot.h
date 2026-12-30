#ifndef SNAPSHOT_H
#define SNAPSHOT_H

#include "consts.h"
#include "streamingacn.h"
#include "sacnsender.h"
#include "sacnlistener.h"
#include <QAbstractTableModel>
#include <QLabel>
#include <QSoundEffect>
#include <QStyledItemDelegate>
#include <QToolButton>

namespace Ui
{
    class Snapshot;
}

struct SnapshotDiff
{
    friend bool operator==(const SnapshotDiff & lhs, const SnapshotDiff & rhs)
    {
        return lhs.values == rhs.values && lhs.changes == rhs.changes;
    }
    friend bool operator!=(const SnapshotDiff & lhs, const SnapshotDiff & rhs) { return !(lhs == rhs); }

    /**
     * Array of current levels.
     */
    std::array<uint8_t, MAX_DMX_ADDRESS> values{};

    /**
     * Array of changes relative to original snapshot.
     *
     * - < 0 = lower than original level.
     * - > 0 = higher than original level.
     * - 0 = changed but returned to original level.
     * - std::nullopt = never changed.
     */
    std::array<std::optional<int>, MAX_DMX_ADDRESS> changes{};
};

/**
 * Hold a source/receiver combo for SnapshotModel.
 */
class SnapshotTransceiver : public QObject
{
    Q_OBJECT
public:

    explicit SnapshotTransceiver(int universe, const CID & cid, const QString & name, QObject * parent = nullptr);

    bool hasData() { return !m_levelData.isEmpty(); }
    const QByteArray & getData() const { return m_levelData; }

    bool isPlaying() const { return m_sender ? m_sender->isSending() : false; }

    int getUniverse() const { return m_sender ? m_sender->universe() : 0; }
    bool setUniverse(int universe);

    uint8_t getPriority() const { return m_sender ? m_sender->perSourcePriority() : 0; }
    bool setPriority(int priority);

    bool isMatching() const { return m_backgroundMatches; }
    const SnapshotDiff & getDiff() const { return m_backgroundDiff; }

Q_SIGNALS:
    void senderStarted();
    void senderStopped();
    void senderTimedOut();
    void snapshotTaken();
    void snapshotMatches();
    void snapshotDiffers();
    void snapshotDiffChanged();

public Q_SLOTS:
    void takeSnapshot();
    void playSnapshot();
    void stopSnapshot();

private:

    QByteArray m_levelData;
    sACNManager::tSender m_sender;
    sACNManager::tListener m_listener;
    std::vector<QMetaObject::Connection> m_listenerConnections;
    bool m_backgroundMatches = false;
    SnapshotDiff m_backgroundDiff;

private Q_SLOTS:

    void levelsChanged();
};

/**
 * Model class to support Snapshots.
 */
class SnapshotModel : public QAbstractTableModel
{
    Q_OBJECT
public:

    enum class Column
    {
        ACTIONS,
        STATUS,
        UNIVERSE,
        PRIORITY
    };
    Q_ENUM(Column)

    enum class Action
    {
        SNAPSHOT,
        PAUSE,
        PLAY,
    };
    Q_ENUM(Action)

    explicit SnapshotModel(int firstUniverse, QObject * parent = nullptr);
    int rowCount(const QModelIndex & parent) const override;
    int columnCount(const QModelIndex & parent) const override;
    QVariant data(const QModelIndex & index, int role) const override;
    bool setData(const QModelIndex & index, const QVariant & value, int role) override;
    void sort(int columnIx, Qt::SortOrder order) override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    bool insertRows(int beforeRow, int count, const QModelIndex & parent) override;
    bool removeRows(int startRow, int count, const QModelIndex & parent) override;
    Qt::ItemFlags flags(const QModelIndex & index) const override;

    const SnapshotTransceiver * getSnap(int row) const;

    bool isPlaying() const;
    bool isMatching() const;
    void doAction(Action action);
    void doAction(int row, Action action);

    bool hasUniverse(int universe) const;

Q_SIGNALS:
    void senderStarted();
    void senderStopped();
    void senderTimedOut();
    void snapshotTaken();
    void snapshotMatches();
    void snapshotDiffers();

private:

    std::vector<std::unique_ptr<SnapshotTransceiver, QScopedPointerDeleteLater>> m_snapshots;
    int m_nextUniverse;
    CID m_cid;


private Q_SLOTS:
    void updateIcons();
    void updateIcons(int row);
};

/**
 * Delegate for Snapshot Table.
 */
class SnapshotTableDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:

    explicit SnapshotTableDelegate(SnapshotModel * model, QObject * parent = nullptr);

    void paint(QPainter * painter, const QStyleOptionViewItem & option, const QModelIndex & index) const override;
    QWidget * createEditor(QWidget * parent, const QStyleOptionViewItem & option, const QModelIndex & index)
        const override;
    void setEditorData(QWidget * editor, const QModelIndex & index) const override;

private:

    SnapshotModel * m_model;

    static QIcon actionIcon(SnapshotModel::Action action);
};

class Snapshot : public QWidget
{
    Q_OBJECT
public:

    explicit Snapshot(int firstUniverse = MIN_SACN_UNIVERSE, QWidget * parent = Q_NULLPTR);
    ~Snapshot();

    enum state
    {
        stSetup,
        stCountDown5,
        stCountDown4,
        stCountDown3,
        stCountDown2,
        stCountDown1,
        stReadyPlayback,
        stPlayback,
        stReplay
    };

    class PlaybackBtn : public QToolButton
    {
    public:

        PlaybackBtn(QWidget * parent = Q_NULLPTR);

        void setPlay();
        void setPause();
    };

    class InfoLbl : public QLabel
    {
    public:

        InfoLbl(QWidget * parent = Q_NULLPTR);

        void setText(Snapshot::state state);
        void setText(const QString & t) { QLabel::setText(t); }
    };

protected slots:
    void counterTick();
    void on_btnSnapshot_pressed();
    void on_btnPlay_pressed();
    void btnPlay_update(bool updateState = false);
    void on_btnAddRow_clicked();
    void on_btnAddRow_rightClicked();
    void on_btnRemoveRow_clicked();
    void senderTimedOut();
    void senderStopped();
    void senderStarted();
    void updateGrid(const SnapshotTransceiver * snap);
    void updateMatchIcon();

protected:

    virtual void resizeEvent(QResizeEvent * event);

private slots:
    void on_snapTable_entered(const QModelIndex & index);
    void onSnapTableSelectionChanged();
    void onSnapshotCountChanged();
    void onSnapshotDataChanged(const QModelIndex &topLeft, const QModelIndex &bottomRight, const QList<int> &roles);

private:

    enum
    {
        COL_BUTTON,
        COL_UNIVERSE,
        COL_PRIORITY,
        COLCOUNT
    };

    void addUniverse(quint16 universe);

    void setState(state s);
    void setState(int s) { setState(static_cast<state>(s)); }
    void saveSnapshot();
    void playSnapshot();
    void stopSnapshot();
    std::set<int> getSelectedSnapshots() const;

    Ui::Snapshot * ui;
    QTimer * m_countdown;
    state m_state;
    QSoundEffect *m_camera, *m_beep;
    SnapshotModel * m_snapshotModel;
    QMetaObject::Connection m_snapGridConnection;
};

#endif // SNAPSHOT_H
