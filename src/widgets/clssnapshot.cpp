#include "clssnapshot.h"

#include "preferences.h"

#include <QHBoxLayout>
#include <QPainter>

clsSnapshot::clsSnapshot(quint16 universe, CID cid, QString name, QWidget * parent)
    : QWidget(parent)
    , m_universe(universe)
    , m_priority(DEFAULT_SACN_PRIORITY)
    , m_cid(cid)
    , m_sbUniverse(new QSpinBox(this))
    , m_sbPriority(new QSpinBox(this))
    , m_btnPlayback(new QToolButton(this))
    , m_lblStatus(new QLabel(this))
    , m_controlWidget(new QWidget(this))
    , m_sender(Q_NULLPTR)
    , m_listener(Q_NULLPTR)
    , m_camera(new QSoundEffect(this))
    , m_backgroundMatches(false)
{
    m_sbUniverse->setMinimum(MIN_SACN_UNIVERSE);
    m_sbUniverse->setMaximum(MAX_SACN_UNIVERSE);
    m_sbUniverse->setValue(m_universe);
    connect(m_sbUniverse, (void (QSpinBox::*)(int))&QSpinBox::valueChanged, [this](int value) { setUniverse(value); });

    m_sbPriority->setMinimum(MIN_SACN_PRIORITY);
    m_sbPriority->setMaximum(Preferences::GetTxMaxUiPriority());
    m_sbPriority->setValue(m_priority);
    connect(m_sbPriority, (void (QSpinBox::*)(int))&QSpinBox::valueChanged, [this](int value) { setPriority(value); });

    connect(m_btnPlayback, &QAbstractButton::clicked, this, &clsSnapshot::btnEnableClicked);
    updateIcons();

    m_sender = sACNManager::Instance().getSender(m_universe, m_cid);
    m_sender->setName(name);
    connect(m_sender.data(), &sACNSentUniverse::sendingTimeout, [this]() { emit senderTimedOut(); });
    setUniverse(m_universe);

    m_btnPlayback->setAutoRaise(true);
    m_controlWidget->setAutoFillBackground(true);
    QHBoxLayout * layout = new QHBoxLayout(m_controlWidget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addStretch();
    layout->addWidget(m_btnPlayback);
    layout->addWidget(m_lblStatus);
    layout->addStretch();

    m_camera->setSource(QUrl("qrc:/sound/camera.wav"));
}

clsSnapshot::~clsSnapshot() {}

void clsSnapshot::setUniverse(quint16 universe)
{
    Q_ASSERT(universe >= MIN_SACN_UNIVERSE);
    Q_ASSERT(universe <= MAX_SACN_UNIVERSE);

    m_universe = universe;

    m_sbUniverse->setValue(m_universe);

    // Bug #197
    //if (m_listener)
    //    m_listener->deleteLater();
    m_listener = sACNManager::Instance().getListener(m_universe);
    connect(m_listener.data(), &sACNListener::levelsChanged, this, &clsSnapshot::levelsChanged);
    connect(m_listener.data(), &sACNListener::sourceFound, this, &clsSnapshot::levelsChanged);
    connect(m_listener.data(), &sACNListener::sourceLost, this, &clsSnapshot::levelsChanged);
    connect(m_listener.data(), &sACNListener::sourceResumed, this, &clsSnapshot::levelsChanged);

    m_sender->setUniverse(m_universe);
}

void clsSnapshot::setPriority(quint8 priority)
{
    Q_ASSERT(priority >= MIN_SACN_PRIORITY);
    Q_ASSERT(priority <= MAX_SACN_PRIORITY);

    m_priority = priority;

    m_sbPriority->setValue(m_priority);

    m_sender->setPerSourcePriority(m_priority);
}

void clsSnapshot::updateIcons()
{
    if (!hasData())
        m_btnPlayback->setIcon(icons[ICON_SNAPSHOT]);
    else if (m_sender->isSending())
    {
        m_btnPlayback->setIcon(icons[ICON_PAUSE]);
    }
    else
        m_btnPlayback->setIcon(icons[ICON_PLAY]);

    if (!hasData())
    {
        m_lblStatus->setPixmap(statusIcons[STATUSICON_NONE]);
        m_lblStatus->setToolTip(statusIconTooltips[STATUSICON_NONE]);
    }
    else if (!m_sender->isSending())
    {
        m_lblStatus->setPixmap(statusIcons[STATUSICON_NONE]);
        m_lblStatus->setToolTip(statusIconTooltips[STATUSICON_NONE]);
    }
    else if (m_backgroundMatches)
    {
        m_lblStatus->setPixmap(statusIcons[STATUSICON_MATCHING]);
        m_lblStatus->setToolTip(statusIconTooltips[STATUSICON_MATCHING]);
    }
    else
    {
        m_lblStatus->setPixmap(statusIcons[STATUSICON_NOTMATCHING]);
        m_lblStatus->setToolTip(statusIconTooltips[STATUSICON_NOTMATCHING]);
    }

    // Enabled status
    m_sbUniverse->setEnabled(!isPlaying());
    m_sbPriority->setEnabled(!isPlaying());
}

void clsSnapshot::takeSnapshot()
{
    m_levelData.clear();

    // Copy current merged universe
    for (int addr = 0; addr < MAX_DMX_ADDRESS; addr++)
    {
        if (m_listener->mergedLevels().at(addr).level == -1)
            m_levelData.append(static_cast<char>(0));
        else
            m_levelData.append(m_listener->mergedLevels().at(addr).level);
    }

    updateIcons();

    emit snapshotTaken();
}

void clsSnapshot::playSnapshot()
{
    if (!hasData())
    {
        updateIcons();
        return;
    }

    m_sender->startSending();
    m_sender->setLevel(
        reinterpret_cast<const quint8 *>(m_levelData.constData()),
        std::min(static_cast<quint16>(m_levelData.size()), static_cast<quint16>(MAX_DMX_ADDRESS)));
    m_backgroundDiff = SnapshotDiff();
    updateIcons();
    emit senderStarted();
}

void clsSnapshot::stopSnapshot()
{
    if (!hasData())
    {
        updateIcons();
        return;
    }

    m_sender->stopSending();
    updateIcons();
    emit senderStopped();
}

void clsSnapshot::btnEnableClicked(bool value)
{
    Q_UNUSED(value);
    if (!hasData())
    {
        m_camera->play();
        takeSnapshot();
        return;
    }
    else if (isPlaying())
        stopSnapshot();
    else
        playSnapshot();
}

void clsSnapshot::levelsChanged()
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
    }

    const bool currentMatches = !(
        currentDiff.values.size() != m_levelData.size()
        || std::memcmp(m_backgroundDiff.values.data(), m_levelData.data(), currentDiff.values.size()) != 0);
    if (currentMatches != m_backgroundMatches)
    {
        m_backgroundMatches = currentMatches;

        if (currentMatches)
        {
            Q_EMIT snapshotMatches();
        }
        else
        {
            Q_EMIT snapshotDiffers();
        }
    }
    if (m_backgroundDiff != currentDiff)
    {
        m_backgroundDiff = currentDiff;
        Q_EMIT(snapshotDiffChanged());
    }

    updateIcons();
}
