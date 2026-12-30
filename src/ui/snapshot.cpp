#include "snapshot.h"
#include "consts.h"
#include "preferences.h"
#include "ui_snapshot.h"
#include <QInputDialog>
#include <QMessageBox>
#include <QMetaEnum>
#include <QSoundEffect>
#include <QSpinBox>
#include <QTimer>

SnapshotTransceiver::SnapshotTransceiver(int universe, const CID & cid, const QString & name, QObject * parent)
    : QObject(parent)
{
    // Setup sender.
    m_sender = sACNManager::Instance().getSender(universe, cid);
    m_sender->setName(name);
    connect(m_sender.data(), &sACNSentUniverse::sendingTimeout, this, &SnapshotTransceiver::senderTimedOut);

    // Setup receiver.
    setUniverse(universe);
}

bool SnapshotTransceiver::setUniverse(int universe)
{
    if (universe < MIN_SACN_UNIVERSE || universe > MAX_SACN_UNIVERSE)
    {
        qWarning() << "Tried to set invalid snapshot universe" << universe;
        return false;
    }

    // Don't want notifications from old listener anymore, but other windows might still be using that listener so the
    // connections won't be auto-removed.
    for (auto & connection : m_listenerConnections)
    {
        disconnect(connection);
    }
    m_listenerConnections.clear();

    m_listener = sACNManager::Instance().getListener(universe);
    m_listenerConnections.emplace_back(
        connect(m_listener.data(), &sACNListener::levelsChanged, this, &SnapshotTransceiver::levelsChanged));
    m_listenerConnections.emplace_back(
        connect(m_listener.data(), &sACNListener::sourceFound, this, &SnapshotTransceiver::levelsChanged));
    m_listenerConnections.emplace_back(
        connect(m_listener.data(), &sACNListener::sourceLost, this, &SnapshotTransceiver::levelsChanged));
    m_listenerConnections.emplace_back(
        connect(m_listener.data(), &sACNListener::sourceResumed, this, &SnapshotTransceiver::levelsChanged));

    m_sender->setUniverse(universe);

    return true;
}

bool SnapshotTransceiver::setPriority(int priority)
{
    if (priority < MIN_SACN_PRIORITY || priority > MAX_SACN_PRIORITY)
    {
        qWarning() << "Tried to set invalid snapshot priority" << priority;
        return false;
    }

    m_sender->setPerSourcePriority(priority);
    return true;
}

void SnapshotTransceiver::takeSnapshot()
{
    m_levelData.clear();

    // Copy current merged universe
    for (const auto level : m_listener->mergedLevelsOnly())
    {
        m_levelData.append(static_cast<char>(std::max(0, level)));
    }

    Q_EMIT(snapshotTaken());
}

void SnapshotTransceiver::playSnapshot()
{
    if (!hasData() || m_sender->isSending())
    {
        return;
    }

    m_sender->startSending();
    m_sender->setLevel(m_levelData);
    m_backgroundDiff = SnapshotDiff();
    Q_EMIT(senderStarted());
}

void SnapshotTransceiver::stopSnapshot()
{
    if (!hasData() || !m_sender->isSending())
    {
        return;
    }
    m_sender->stopSending();
    Q_EMIT(senderStopped());
}

void SnapshotTransceiver::levelsChanged()
{
    SnapshotDiff currentDiff;
    const auto mergedLevels = m_listener->mergedLevels();
    for (int addr = 0; addr < MAX_DMX_ADDRESS; ++addr)
    {
        const auto & merged = addr < mergedLevels.size() ? mergedLevels[addr] : sACNMergedAddress();

        // Check if snapshot data matches data from other sources.
        int level = 0;
        if ((merged.winningSource) && (merged.winningSource->src_cid == m_sender->cid()))
        {
            // I'm winning....
            if (merged.otherSources.isEmpty())
            {
                //...and the only source
                level = merged.level;
            }
            else
            {
                // ...find highest background priority
                int priority = 0;
                for (auto source : merged.otherSources)
                {
                    if (source->doing_per_channel)
                    {
                        if (source->priority_array[addr] > priority)
                        {
                            priority = source->priority;
                            level = source->level_array[addr];
                        }
                    }
                    else
                    {
                        if (source->priority > priority)
                        {
                            priority = source->priority;
                            level = source->level_array[addr];
                        }
                    }
                }
            }
        }
        else
        {
            // I'm not winning...
            level = merged.level;
        }
        currentDiff.values[addr] = level;

        // Calculate change.
        // Only consider changes if they come from a source (level = -1 means no source)
        if (level >= 0)
        {
            const uint8_t snapLevel = addr < m_levelData.size() ? m_levelData[addr] : 0;
            const auto levelDiff = 0 - (snapLevel - level);
            if (levelDiff != 0 || m_backgroundDiff.changes[addr].has_value())
            {
                currentDiff.changes[addr] = levelDiff;
            }
        }
        else
        {
            currentDiff.values[addr] = 0;
        }
    }

    const bool currentMatches = currentDiff.values.size() == m_levelData.size()
        && std::memcmp(currentDiff.values.data(), m_levelData.data(), currentDiff.values.size()) == 0;
    if (currentMatches != m_backgroundMatches)
    {
        m_backgroundMatches = currentMatches;

        if (currentMatches)
        {
            Q_EMIT(snapshotMatches());
        }
        else
        {
            Q_EMIT(snapshotDiffers());
        }
    }
    if (m_backgroundDiff != currentDiff)
    {
        m_backgroundDiff = currentDiff;
        Q_EMIT(snapshotDiffChanged());
    }
}

SnapshotModel::SnapshotModel(int firstUniverse, QObject * parent)
    : QAbstractTableModel(parent), m_nextUniverse(firstUniverse), m_cid(CID::CreateCid())
{}

int SnapshotModel::rowCount(const QModelIndex & parent) const
{
    return m_snapshots.size();
}

int SnapshotModel::columnCount(const QModelIndex & parent) const
{
    return QMetaEnum::fromType<Column>().keyCount();
}

QVariant SnapshotModel::data(const QModelIndex & index, int role) const
{
    if (!index.isValid() || index.row() >= m_snapshots.size())
    {
        return {};
    }
    const auto column = static_cast<Column>(index.column());
    const auto & snap = m_snapshots[index.row()];

    if (column == Column::ACTIONS)
    {
        if (role == Qt::DisplayRole || role == Qt::EditRole)
        {
            if (!snap->hasData())
            {
                return QVariant::fromValue(Action::SNAPSHOT);
            }
            else if (snap->isPlaying())
            {
                return QVariant::fromValue(Action::PAUSE);
            }
            else
            {
                return QVariant::fromValue(Action::PLAY);
            }
        }
    }
    else if (column == Column::STATUS)
    {
        if (role == Qt::DecorationRole)
        {
            if (!snap->hasData() || !snap->isPlaying())
            {
                return QIcon{};
            }
            else if (snap->isMatching())
            {
                return QIcon(":/icons/ledgreen.png");
            }
            else
            {
                return QIcon(":/icons/ledred.png");
            }
        }
        else if (role == Qt::ToolTipRole)
        {
            if (!snap->hasData() || !snap->isPlaying())
            {
                return {};
            }
            else if (snap->isMatching())
            {
                return tr("The snapshot <i>matches</i> the other sources in this universe");
            }
            else
            {
                return tr("The snapshot <i>does not match</i> the other sources in this universe");
            }
        }
    }
    else if (column == Column::UNIVERSE)
    {
        if (role == Qt::DisplayRole || role == Qt::EditRole)
        {
            return snap->getUniverse();
        }
    }
    else if (column == Column::PRIORITY)
    {
        if (role == Qt::DisplayRole || role == Qt::EditRole)
        {
            return snap->getPriority();
        }
    }

    return {};
}

bool SnapshotModel::setData(const QModelIndex & index, const QVariant & value, int role)
{
    if (!index.isValid() || !value.isValid() || index.row() >= m_snapshots.size() || role != Qt::EditRole)
    {
        return false;
    }
    const auto column = static_cast<Column>(index.column());
    auto & snap = m_snapshots[index.row()];
    bool success = false;
    bool ok;

    if (column == Column::UNIVERSE)
    {
        const auto newUniverse = value.toInt(&ok);
        if (ok)
        {
            success = snap->setUniverse(newUniverse);
            if (success)
            {
                m_nextUniverse = newUniverse + 1;
            }
        }
    }
    else if (column == Column::PRIORITY)
    {
        const auto newPriority = value.toInt(&ok);
        if (ok)
        {
            success = snap->setPriority(newPriority);
        }
    }

    if (success)
    {
        Q_EMIT(dataChanged(index, index));
    }
    return success;
}

void SnapshotModel::sort(int columnIx, Qt::SortOrder order)
{
    using ModelSnap = decltype(m_snapshots)::value_type;
    const auto column = static_cast<Column>(columnIx);
    std::function<bool(int, int)> op;
    if (order == Qt::AscendingOrder)
    {
        op = std::less{};
    }
    else
    {
        op = std::greater{};
    }

    beginResetModel();
    if (column == Column::ACTIONS)
    {
        std::sort(
            m_snapshots.begin(),
            m_snapshots.end(),
            [&op](const ModelSnap & lhs, const ModelSnap & rhs)
            {
                if (lhs->hasData() != rhs->hasData())
                {
                    return op(lhs->hasData(), rhs->hasData());
                }
                return op(lhs->isPlaying(), rhs->isPlaying());
            });
    }
    else if (column == Column::STATUS)
    {
        std::sort(
            m_snapshots.begin(),
            m_snapshots.end(),
            [&op](const ModelSnap & lhs, const ModelSnap & rhs)
            {
                // These two fields mean the same thing for sorting purposes.
                const auto lhsMatchable = lhs->hasData() && lhs->isPlaying();
                const auto rhsMatchable = rhs->hasData() && rhs->isPlaying();
                if (lhsMatchable != rhsMatchable)
                {
                    return op(lhsMatchable, rhsMatchable);
                }
                return op(lhs->isMatching(), rhs->isMatching());
            });
    }
    else if (column == Column::UNIVERSE)
    {
        std::sort(
            m_snapshots.begin(),
            m_snapshots.end(),
            [&op](const ModelSnap & lhs, const ModelSnap & rhs) { return op(lhs->getUniverse(), rhs->getUniverse()); });
    }
    else if (column == Column::PRIORITY)
    {
        std::sort(
            m_snapshots.begin(),
            m_snapshots.end(),
            [&op](const ModelSnap & lhs, const ModelSnap & rhs) { return op(lhs->getPriority(), rhs->getPriority()); });
    }
    endResetModel();
}

QVariant SnapshotModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal)
    {
        const auto column = static_cast<Column>(section);
        if (role == Qt::DisplayRole)
        {
            switch (column)
            {
                case Column::ACTIONS: return {};
                case Column::STATUS: return tr("Status");
                case Column::UNIVERSE: return tr("Universe");
                case Column::PRIORITY: return tr("Priority");
            }
        }
    }

    return {};
}

bool SnapshotModel::insertRows(int beforeRow, int count, const QModelIndex & parent)
{
    if (beforeRow > m_snapshots.size())
    {
        return false;
    }

    beginInsertRows({}, beforeRow, beforeRow + count - 1);
    for (int rowIx = beforeRow; rowIx < beforeRow + count; ++rowIx)
    {
        auto snap = m_snapshots.emplace(
            m_snapshots.begin() + rowIx,
            new SnapshotTransceiver(
                m_nextUniverse++,
                m_cid,
                tr("%1 - Snapshot").arg(Preferences::Instance().GetDefaultTransmitName())));

        const auto rowUpdateIcons = [this, rowIx]() { updateIcons(rowIx); };
        connect(snap->get(), &SnapshotTransceiver::senderStarted, this, rowUpdateIcons);
        connect(snap->get(), &SnapshotTransceiver::senderStarted, this, &SnapshotModel::senderStarted);
        connect(snap->get(), &SnapshotTransceiver::senderStopped, this, rowUpdateIcons);
        connect(snap->get(), &SnapshotTransceiver::senderStopped, this, &SnapshotModel::senderStopped);
        connect(snap->get(), &SnapshotTransceiver::senderTimedOut, this, rowUpdateIcons);
        connect(snap->get(), &SnapshotTransceiver::senderTimedOut, this, &SnapshotModel::senderTimedOut);
        connect(snap->get(), &SnapshotTransceiver::snapshotTaken, this, rowUpdateIcons);
        connect(snap->get(), &SnapshotTransceiver::snapshotTaken, this, &SnapshotModel::snapshotTaken);
        connect(snap->get(), &SnapshotTransceiver::snapshotMatches, this, rowUpdateIcons);
        connect(snap->get(), &SnapshotTransceiver::snapshotMatches, this, &SnapshotModel::snapshotMatches);
        connect(snap->get(), &SnapshotTransceiver::snapshotDiffers, this, rowUpdateIcons);
        connect(snap->get(), &SnapshotTransceiver::snapshotDiffers, this, &SnapshotModel::snapshotDiffers);
    }
    endInsertRows();
    return true;
}

bool SnapshotModel::removeRows(int startRow, int count, const QModelIndex & parent)
{
    if (startRow + count > m_snapshots.size())
    {
        return false;
    }

    beginRemoveRows({}, startRow, startRow + count - 1);
    m_snapshots.erase(m_snapshots.begin() + startRow, m_snapshots.begin() + startRow + count);
    endRemoveRows();
    return true;
}

Qt::ItemFlags SnapshotModel::flags(const QModelIndex & index) const
{
    const auto defaultFlags = QAbstractTableModel::flags(index);
    if (!index.isValid() || index.row() >= m_snapshots.size())
    {
        return defaultFlags;
    }

    const auto column = static_cast<Column>(index.column());
    const auto & snap = m_snapshots[index.row()];
    switch (column)
    {
        case Column::ACTIONS:
        case Column::STATUS: return defaultFlags;
        case Column::UNIVERSE:
        case Column::PRIORITY: return defaultFlags | (!snap->isPlaying() ? Qt::ItemIsEditable : Qt::NoItemFlags);
    }
    Q_UNREACHABLE();
}

const SnapshotTransceiver * SnapshotModel::getSnap(int row) const
{
    return m_snapshots.at(row).get();
}

bool SnapshotModel::isPlaying() const
{
    for (const auto & snap : m_snapshots)
    {
        if (snap->isPlaying())
        {
            return true;
        }
    }
    return false;
}

bool SnapshotModel::isMatching() const
{
    for (const auto & snap : m_snapshots)
    {
        if (!snap->isMatching())
        {
            return false;
        }
    }
    return true;
}

void SnapshotModel::doAction(Action action)
{
    if (m_snapshots.empty())
    {
        return;
    }

    for (auto row = 0; row < m_snapshots.size(); ++row)
    {
        doAction(row, action);
    }
}

void SnapshotModel::doAction(int row, Action action)
{
    if (row >= m_snapshots.size())
    {
        qWarning() << "Tried to do action" << action << "out of bounds";
        return;
    }

    auto & snap = m_snapshots[row];
    switch (action)
    {
        case Action::SNAPSHOT: snap->takeSnapshot(); break;
        case Action::PAUSE: snap->stopSnapshot(); break;
        case Action::PLAY: snap->playSnapshot(); break;
    }
    updateIcons(row);
}

bool SnapshotModel::hasUniverse(int universe) const
{
    for (const auto & snap : m_snapshots)
    {
        if (snap->getUniverse() == universe)
        {
            return true;
        }
    }

    return false;
}

void SnapshotModel::updateIcons()
{
    Q_EMIT(dataChanged(
        index(0, static_cast<int>(Column::ACTIONS)),
        index(rowCount({}), static_cast<int>(Column::STATUS))));
}

void SnapshotModel::updateIcons(int row)
{
    Q_EMIT(dataChanged(index(row, static_cast<int>(Column::ACTIONS)), index(row, static_cast<int>(Column::STATUS))));
}

SnapshotTableDelegate::SnapshotTableDelegate(SnapshotModel * model, QObject * parent)
    : QStyledItemDelegate(parent), m_model(model)
{}

void SnapshotTableDelegate::paint(QPainter * painter, const QStyleOptionViewItem & option, const QModelIndex & index)
    const
{
    const auto column = static_cast<SnapshotModel::Column>(index.column());
    if (column == SnapshotModel::Column::ACTIONS)
    {
        const auto action = index.data(Qt::EditRole).value<SnapshotModel::Action>();
        QStyleOptionButton buttonOption;
        buttonOption.icon = actionIcon(action);
        buttonOption.iconSize = option.decorationSize;
        buttonOption.state = option.state;
        buttonOption.rect = option.rect;
        qApp->style()->drawControl(QStyle::CE_PushButton, &buttonOption, painter);
    }
    else
    {
        QStyledItemDelegate::paint(painter, option, index);
    }
}

QWidget * SnapshotTableDelegate::createEditor(
    QWidget * parent,
    const QStyleOptionViewItem & option,
    const QModelIndex & index) const
{
    const auto column = static_cast<SnapshotModel::Column>(index.column());
    if (column == SnapshotModel::Column::ACTIONS)
    {
        return new QPushButton(parent);
    }
    else if (column == SnapshotModel::Column::UNIVERSE)
    {
        auto editor = qobject_cast<QSpinBox *>(QStyledItemDelegate::createEditor(parent, option, index));
        Q_ASSERT(editor);
        editor->setMinimum(MIN_SACN_UNIVERSE);
        editor->setMaximum(MAX_SACN_UNIVERSE);
        return editor;
    }
    else if (column == SnapshotModel::Column::PRIORITY)
    {
        auto editor = qobject_cast<QSpinBox *>(QStyledItemDelegate::createEditor(parent, option, index));
        Q_ASSERT(editor);
        editor->setMinimum(MIN_SACN_PRIORITY);
        editor->setMaximum(MAX_SACN_PRIORITY);
        return editor;
    }

    return QStyledItemDelegate::createEditor(parent, option, index);
}

void SnapshotTableDelegate::setEditorData(QWidget * editor, const QModelIndex & index) const
{
    const auto row = index.row();
    const auto column = static_cast<SnapshotModel::Column>(index.column());
    if (column == SnapshotModel::Column::ACTIONS)
    {
        const auto action = index.data(Qt::EditRole).value<SnapshotModel::Action>();
        auto editorButton = qobject_cast<QPushButton *>(editor);
        Q_ASSERT(editorButton);
        editorButton->setIcon(actionIcon(action));
        connect(editorButton, &QPushButton::clicked, [this, row, action]() { m_model->doAction(row, action); });
    }
    else
    {
        QStyledItemDelegate::setEditorData(editor, index);
    }
}

QIcon SnapshotTableDelegate::actionIcon(SnapshotModel::Action action)
{
    switch (action)
    {
        case SnapshotModel::Action::SNAPSHOT: return QIcon(":/icons/snapshot.png");
        case SnapshotModel::Action::PAUSE: return QIcon(":/icons/pause.png");
        case SnapshotModel::Action::PLAY: return QIcon(":/icons/play.png");
    }
    Q_UNREACHABLE();
}

Snapshot::PlaybackBtn::PlaybackBtn(QWidget * parent)
    : QToolButton(parent)
{
    setPlay();
}

void Snapshot::PlaybackBtn::setPlay()
{
    this->setIcon(QIcon(":/icons/play.png"));
    this->setText(tr("Playback All Snapshots"));
}

void Snapshot::PlaybackBtn::setPause()
{
    this->setIcon(QIcon(":/icons/pause.png"));
    this->setText(tr("Stop All Playback"));
}

Snapshot::InfoLbl::InfoLbl(QWidget * parent)
    : QLabel(parent)
{
    setText(stSetup);
}

void Snapshot::InfoLbl::setText(Snapshot::state state)
{
    switch (state)
    {
        case stSetup:
            setText(tr("Add the universes you want to capture, then press Snapshot to capture a look"));
            break;
        case stCountDown5: Q_FALLTHROUGH();
        case stCountDown4: Q_FALLTHROUGH();
        case stCountDown3: Q_FALLTHROUGH();
        case stCountDown2: Q_FALLTHROUGH();
        case stCountDown1: setText(tr("Capturing snapshot in...")); break;
        case stReadyPlayback: Q_FALLTHROUGH();
        case stReplay: setText(tr("Press Play to playback snapshot")); break;
        case stPlayback: setText(tr("Replaying Data")); break;
    }
}

Snapshot::Snapshot(int firstUniverse, QWidget * parent)
    : QWidget(parent)
    , ui(new Ui::Snapshot)
    , m_countdown(new QTimer(this))
    , m_camera(new QSoundEffect(this))
    , m_beep(new QSoundEffect(this))
    , m_snapshotModel(new SnapshotModel(firstUniverse, this))
{
    ui->setupUi(this);

    m_camera->setSource(QUrl("qrc:/sound/camera.wav"));
    m_beep->setSource(QUrl("qrc:/sound/beep.wav"));

    connect(m_countdown, &QTimer::timeout, this, &Snapshot::counterTick);

    ui->snapTable->setModel(m_snapshotModel);
    auto snapTableDelegate = new SnapshotTableDelegate(m_snapshotModel, this);
    ui->snapTable->setItemDelegate(snapTableDelegate);
    connect(m_snapshotModel, &SnapshotModel::senderStarted, this, &Snapshot::senderStarted);
    connect(m_snapshotModel, &SnapshotModel::senderStopped, this, &Snapshot::senderStopped);
    connect(m_snapshotModel, &SnapshotModel::senderTimedOut, this, &Snapshot::senderTimedOut);
    connect(m_snapshotModel, &SnapshotModel::snapshotTaken, this, [this]() { ui->btnPlay->setEnabled(true); });
    connect(m_snapshotModel, &SnapshotModel::snapshotMatches, this, &Snapshot::updateMatchIcon);
    connect(m_snapshotModel, &SnapshotModel::snapshotDiffers, this, &Snapshot::updateMatchIcon);
    connect(m_snapshotModel, &SnapshotModel::rowsInserted, this, &Snapshot::onSnapshotCountChanged);
    connect(m_snapshotModel, &SnapshotModel::modelReset, this, &Snapshot::onSnapshotCountChanged);
    connect(m_snapshotModel, &SnapshotModel::dataChanged, this, &Snapshot::onSnapshotDataChanged);
    connect(
        ui->snapTable->selectionModel(),
        &QItemSelectionModel::selectionChanged,
        this,
        &Snapshot::onSnapTableSelectionChanged);

    setState(stSetup);
}

Snapshot::~Snapshot()
{
    stopSnapshot();
    delete ui;
}

Snapshot::state & operator++(Snapshot::state & s) // Prefix
{
    switch (s)
    {
        case Snapshot::state::stCountDown5: return s = Snapshot::state::stCountDown4;
        case Snapshot::state::stCountDown4: return s = Snapshot::state::stCountDown3;
        case Snapshot::state::stCountDown3: return s = Snapshot::state::stCountDown2;
        case Snapshot::state::stCountDown2: return s = Snapshot::state::stCountDown1;
        case Snapshot::state::stCountDown1: return s = Snapshot::state::stReadyPlayback;
        default: return s;
    }
}

void Snapshot::on_btnAddRow_clicked()
{
    m_snapshotModel->insertRow(m_snapshotModel->rowCount({}));
}

void Snapshot::on_btnAddRow_rightClicked()
{
    bool ok;
    QString rawInput = QInputDialog::getText(
        this,
        tr("Capture universes"),
        tr("List of capture universes"),
        QLineEdit::Normal,
        "1,2,3,4-10",
        &ok);

    if (!ok) return;

    // Decode the string range of universes
    auto strList = rawInput.split(",", Qt::SkipEmptyParts);
    std::set<int> universeList;
    for (const auto & item : std::as_const(strList))
    {
        if (item.contains("-"))
        {
            // Ranges
            auto strRange = item.split("-", Qt::SkipEmptyParts);
            auto first = strRange.first().toInt(&ok);
            if (!ok)
            {
                continue;
            }
            auto last = strRange.last().toInt(&ok);
            if (!ok)
            {
                continue;
            }
            if (first > last)
            {
                std::swap(first, last);
            }
            for (auto universe = first; universe <= last; ++universe)
            {
                if (universe >= MIN_SACN_UNIVERSE && universe <= MAX_SACN_UNIVERSE)
                {
                    universeList.insert(universe);
                }
            }
        }
        else
        {
            // Singles
            auto universe = item.toInt(&ok);
            if (ok && universe >= MIN_SACN_UNIVERSE && universe <= MAX_SACN_UNIVERSE)
            {
                universeList.insert(universe);
            }
        }
    }

    qDebug() << "Snapshot add list raw" << rawInput;
    qDebug() << "Snapshot add list parsed" << universeList;

    if (universeList.size() >= 100)
    {
        auto warningReply = QMessageBox::warning(
            this,
            tr("Warning"),
            tr("Adding a large number of universes\r\n"
               "may cause instability and take a long time\r\n"
               "\r\n"
               "Continue?"),
            QMessageBox::Yes | QMessageBox::No);
        if (warningReply == QMessageBox::No) return;
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (const auto universe : universeList)
    {
        // Do this one at a time to avoid slowdown when starting up many sources/receivers.
        addUniverse(universe);
        QCoreApplication::processEvents();
    }
    QApplication::restoreOverrideCursor();
}

void Snapshot::on_btnRemoveRow_clicked()
{
    // Get selected rows
    std::set<int> rows;
    for (const auto & selection : ui->snapTable->selectionModel()->selectedRows())
    {
        rows.insert(selection.row());
    }

    // Remove from bottom
    for (auto row = rows.crbegin(); row != rows.crend(); ++row)
    {
        m_snapshotModel->removeRow(*row);
    }
    ui->btnSnapshot->setEnabled(m_snapshotModel->rowCount({}) > 0);
    setState(stSetup);
}

void Snapshot::addUniverse(quint16 universe)
{
    if (universe < MIN_SACN_UNIVERSE || universe > MAX_SACN_UNIVERSE)
    {
        qWarning() << "Tried to add universe" << universe << "out of range";
        return;
    }

    // Check it's not a duplicate
    if (m_snapshotModel->hasUniverse(universe))
    {
        return;
    }

    // Add new snapshot item
    m_snapshotModel->insertRow(m_snapshotModel->rowCount({}));
    m_snapshotModel->setData(
        m_snapshotModel->index(m_snapshotModel->rowCount({}) - 1, static_cast<int>(SnapshotModel::Column::UNIVERSE)),
        universe,
        Qt::EditRole);
}

void Snapshot::setState(state s)
{
    // Info Label Text
    ui->lbInfo->setText(s);

    // Play Button Text and Icon
    btnPlay_update();

    updateMatchIcon();

    switch (s)
    {
        case stSetup:
            ui->btnPlay->setEnabled(false);
            ui->btnSnapshot->setEnabled(m_snapshotModel->rowCount({}) > 0);
            ui->lbTimer->hide();
            ui->btnAddRow->setEnabled(true);
            onSnapTableSelectionChanged();
            break;
        case stCountDown5: Q_FALLTHROUGH();
        case stCountDown4: Q_FALLTHROUGH();
        case stCountDown3: Q_FALLTHROUGH();
        case stCountDown2: Q_FALLTHROUGH();
        case stCountDown1:
            ui->btnAddRow->setEnabled(false);
            ui->btnRemoveRow->setEnabled(false);
            ui->btnSnapshot->setEnabled(false);
            ui->lbTimer->setText(QString::number(1 + stCountDown1 - s));
            ui->lbTimer->show();
            m_beep->play();
            m_countdown->start(1000);
            break;
        case stReadyPlayback:
            m_camera->play();
            saveSnapshot();
            Q_FALLTHROUGH();
        case stReplay:
            ui->btnPlay->setEnabled(true);
            ui->btnSnapshot->setEnabled(true);
            ui->lbTimer->hide();
            ui->btnAddRow->setEnabled(true);
            onSnapTableSelectionChanged();
            break;
        case stPlayback:
            ui->btnPlay->setEnabled(true);
            ui->btnSnapshot->setEnabled(false);
            ui->lbTimer->hide();
            ui->btnAddRow->setEnabled(false);
            ui->btnRemoveRow->setEnabled(false);
            break;
    }
    m_state = s;
}

void Snapshot::counterTick()
{
    if (m_state != stReadyPlayback)
        setState(++m_state);
    else
        m_countdown->stop();
}

void Snapshot::on_btnSnapshot_pressed()
{
    setState(stCountDown5);
}

void Snapshot::btnPlay_update(bool updateState)
{
    if (m_snapshotModel->isPlaying())
    {
        ui->btnPlay->setPause();
        if (updateState && m_state != stPlayback)
        {
            setState(stPlayback);
        }
    }
    else
    {
        ui->btnPlay->setPlay();
        if (updateState && m_state != stReplay)
        {
            setState(stReplay);
        }
    }
}

void Snapshot::on_btnPlay_pressed()
{
    if (m_state != stPlayback)
    {
        playSnapshot();
        setState(stPlayback);
    }
    else
    {
        stopSnapshot();
        setState(stReplay);
    }
}

void Snapshot::saveSnapshot()
{
    m_snapshotModel->doAction(SnapshotModel::Action::SNAPSHOT);
}

void Snapshot::playSnapshot()
{
    m_snapshotModel->doAction(SnapshotModel::Action::PLAY);
}

void Snapshot::stopSnapshot()
{
    m_snapshotModel->doAction(SnapshotModel::Action::PAUSE);
}

std::set<int> Snapshot::getSelectedSnapshots() const
{
    // QItemSelectionModel's logic is unreliable, so build our own list of selected rows.
    std::set<int> selectedRows;
    for (const auto index : ui->snapTable->selectionModel()->selectedIndexes())
    {
        selectedRows.insert(index.row());
    }
    return selectedRows;
}

void Snapshot::resizeEvent(QResizeEvent * event)
{
    QWidget::resizeEvent(event);
    ui->snapTable->resizeColumnsToContents();
}

void Snapshot::senderTimedOut()
{
    senderStopped();
}

void Snapshot::senderStarted()
{
    btnPlay_update(true);
}

void Snapshot::senderStopped()
{
    btnPlay_update(true);
}

void Snapshot::on_snapTable_entered(const QModelIndex & index)
{
    const auto column = static_cast<SnapshotModel::Column>(index.column());
    if (column == SnapshotModel::Column::ACTIONS)
    {
        // Make button usable.
        ui->snapTable->openPersistentEditor(index);
    }
}

void Snapshot::onSnapTableSelectionChanged()
{
    const auto selectedRows = getSelectedSnapshots();

    // Update remove row button.
    if ((m_state == stReadyPlayback) || (m_state == stReplay) || (m_state == stSetup))
    {
        ui->btnRemoveRow->setEnabled(!selectedRows.empty());
    }
    else
    {
        ui->btnRemoveRow->setEnabled(false);
    }

    if (selectedRows.size() == 1)
    {
        const auto snap = m_snapshotModel->getSnap(*selectedRows.begin());
        disconnect(m_snapGridConnection);
        m_snapGridConnection = connect(
            snap,
            &SnapshotTransceiver::snapshotDiffChanged,
            [this, snap]() { updateGrid(snap); });
        updateGrid(snap);
    }
    else
    {
        ui->gbSnapView->setTitle(tr("No Snapshot Selected"));
        disconnect(m_snapGridConnection);
        updateGrid(nullptr);
    }
}

void Snapshot::onSnapshotCountChanged()
{
    setState(stSetup);
}

void Snapshot::onSnapshotDataChanged(
    const QModelIndex & topLeft,
    const QModelIndex & bottomRight,
    const QList<int> & roles)
{
    const auto selectedRows = getSelectedSnapshots();
    if (selectedRows.size() != 1)
    {
        // Don't care when more than one row is selected or no rows selected.
        return;
    }
    const auto row = *selectedRows.begin();
    if (row < topLeft.row() || row > bottomRight.row())
    {
        // Current row not in changed range.
        return;
    }

    updateGrid(m_snapshotModel->getSnap(row));
}

void Snapshot::updateGrid(const SnapshotTransceiver * snap)
{
    const auto prefs = Preferences::Instance();
    if (snap == nullptr)
    {
        ui->snapView->setAllCellColor(prefs.colorForFlicker({}));
        for (int addr = 0; addr < 512; ++addr)
        {
            ui->snapView->setCellValue(addr, {});
        }
    }
    else if (snap->isPlaying())
    {
        ui->gbSnapView->setTitle(tr("Compared With Background (Universe %1)").arg(snap->getUniverse()));

        // Show background values colored by their difference to the snapshot values.
        const auto & diff = snap->getDiff();
        Q_ASSERT(diff.values.size() == diff.changes.size());
        for (int addr = 0; addr < diff.values.size(); ++addr)
        {
            const auto cellColor = prefs.colorForFlicker(diff.changes[addr]);
            ui->snapView->setCellColor(addr, cellColor);

            const auto level = diff.values[addr];
            const auto cellText = level < 0 ? QString() : prefs.GetFormattedValue(level);
            ui->snapView->setCellValue(addr, cellText);
        }
    }
    else
    {
        ui->gbSnapView->setTitle(tr("Snapshot Contents (Universe %1)").arg(snap->getUniverse()));

        // Show snapshot values.
        ui->snapView->setAllCellColor(prefs.colorForFlicker({}));
        const auto & levels = snap->getData();
        int addr = 0;
        for (; addr < levels.size(); ++addr)
        {
            ui->snapView->setCellValue(addr, prefs.GetFormattedValue(static_cast<uint8_t>(levels[addr])));
        }
        for (; addr < 512; ++addr)
        {
            // For incomplete snapshots, fill the remainder with empty cells.
            ui->snapView->setCellValue(addr, {});
        }
    }
}

void Snapshot::updateMatchIcon()
{
    if (m_state == stPlayback)
    {
        if (m_snapshotModel->isMatching())
        {
            ui->lblMatching->setPixmap(QPixmap(":/icons/ledgreen.png"));
            ui->lblMatching->setToolTip(tr("All sources <i>match</i> the background levels"));
        }
        else
        {
            ui->lblMatching->setPixmap(QPixmap(":/icons/ledred.png"));
            ui->lblMatching->setToolTip(tr("Not all sources match the background levels"));
        }
    }
    else
    {
        ui->lblMatching->setPixmap(QPixmap());
    }
}
