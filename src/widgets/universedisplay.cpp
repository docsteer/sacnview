// Copyright 2016 Tom Steer
// http://www.tomsteer.net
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

#include "universedisplay.h"
#include "preferences.h"

#include <QTimerEvent>

UniverseDisplay::UniverseDisplay(QWidget * parent)
    : GridWidget(parent), m_sources(MAX_DMX_ADDRESS, sACNMergedAddress())
{}

void UniverseDisplay::setShowChannelPriority(bool enable)
{
    if (m_showChannelPriority == enable) return;
    m_showChannelPriority = enable;
    emit showChannelPriorityChanged(enable);
    updateCellHeight();
    // Refresh
    levelsChanged();
}

void UniverseDisplay::setStableCompareTime(qint64 milliseconds)
{
    if (m_stableCompareTime == milliseconds) return;

    m_stableCompareTime = milliseconds;

    updateUniverseCompareTimer();

    emit stableCompareTimeChanged();
}

const QColor & UniverseDisplay::flickerHigherColor()
{
    switch (Preferences::Instance().GetTheme())
    {
        default:
        case Themes::LIGHT:
        {
            static const QColor highLight(0x8d, 0x32, 0xfd);
            return highLight;
        }
        case Themes::DARK: static const QColor highDark(0x46, 0x19, 0x7e); return highDark;
    }
}

const QColor & UniverseDisplay::flickerLowerColor()
{
    switch (Preferences::Instance().GetTheme())
    {
        default:
        case Themes::LIGHT:
        {
            static const QColor lowLight(0x04, 0xfd, 0x44);
            return lowLight;
        }
        case Themes::DARK:
        {
            static const QColor lowDark(0x02, 0x7e, 0x22);
            return lowDark;
        }
    }
}

const QColor & UniverseDisplay::flickerChangedColor()
{
    switch (Preferences::Instance().GetTheme())
    {
        default:
        case Themes::LIGHT:
        {
            static const QColor changeLight(0xfb, 0x09, 0x09);
            return changeLight;
        }
        case Themes::DARK:
        {
            static const QColor changeDark(0x7d, 0x04, 0x04);
            return changeDark;
        }
    }
}

QColor UniverseDisplay::unpatchedColor()
{
    switch (Preferences::Instance().GetTheme())
    {
        default:
        case Themes::LIGHT:
        {
            return QColor(Qt::white);
        }
        case Themes::DARK:
        {
            return QColor(Qt::black);
        }
    }
}

void UniverseDisplay::setUniverse(int universe)
{
    // Don't search if we have already found, eg pause-continue
    if (!(m_listener && m_listener->universe() == universe))
    {
        m_listener = sACNManager::Instance().getListener(universe);
    }

    connect(m_listener.data(), &sACNListener::levelsChanged, this, &UniverseDisplay::levelsChanged);

    // Restart comparison
    setCompareToUniverse(getCompareToUniverse());

    levelsChanged();
    emit universeChanged();
}

void UniverseDisplay::pause()
{
    m_listener->disconnect(this);
    if (m_compareListener) m_compareListener->disconnect(this);
}

void UniverseDisplay::filterByCid(const CID & cid)
{
    m_soloCid = cid;
    levelsChanged();
}

void UniverseDisplay::levelsChanged()
{
    if (!m_listener) return;

    if (m_compareListener)
    {
        // Mark approx timestamp of main level changes
        const qint64 timestamp = sACNManager::elapsed();
        sACNMergedSourceList newSources = m_listener->mergedLevels();

        for (size_t i = 0; i < newSources.size(); ++i)
        {
            if (newSources[i].level != m_sources[i].level) m_compareTimestamp[i] = timestamp;
        }
        std::swap(newSources, m_sources);

        updateUniverseCompare();
        return;
    }

    m_sources = m_listener->mergedLevels();

    const Preferences & pref = Preferences::Instance();
    for (int addr = 0; addr < m_sources.count(); ++addr)
    {
        const auto & mergedData = m_sources[addr];

        QString cellText;
        QColor cellColor = unpatchedColor();
        std::optional<int> level;
        std::optional<int> priority;
        if (mergedData.winningSource && addr < mergedData.winningSource->slot_count)
        {
            if (m_soloCid.isNull() || m_soloCid == mergedData.winningSource->src_cid)
            {
                // Not filtering or filtered source is winning.
                level = mergedData.level;
                priority = mergedData.winningPriority;
                cellColor = Preferences::Instance().colorForCID(mergedData.winningSource->src_cid);
            }
            else
            {
                // Pull level/priority from filtered source.
                for (const auto source : mergedData.otherSources)
                {
                    if (source->src_cid == m_soloCid)
                    {
                        level = source->level_array[addr];
                        priority = source->doing_per_channel ? source->priority_array[addr] : source->priority;
                        cellColor = Preferences::Instance().colorForCID(source->src_cid);
                        break;
                    }
                }
            }
            if (m_soloCid.isNull() && m_flickerFinder)
            {
                // Only show flicker finder colors when not soloing.
                if (mergedData.level > m_compareLevels[addr])
                {
                    cellColor = flickerHigherColor();
                    m_compareDifference[addr] = 1;
                }
                else if (mergedData.level < m_compareLevels[addr])
                {
                    cellColor = flickerLowerColor();
                    m_compareDifference[addr] = 1;
                }
                else if (m_compareDifference[addr] != 0)
                {
                    cellColor = flickerChangedColor();
                } else
                {
                    cellColor = unpatchedColor();
                }
            }
        }
        if (level.has_value())
        {
            cellText = pref.GetFormattedValue(*level);
            if (m_showChannelPriority && priority.has_value())
            {
                cellText.append('\n');
                cellText.append(QString::number(*priority));
            }
        }
        setCellColor(addr, cellColor);
        setCellValue(addr, cellText);
    }
    update();
}

void UniverseDisplay::compareLevelsChanged()
{
    if (!m_compareListener) return;

    std::array<int, MAX_DMX_ADDRESS> newLevels = m_compareListener->mergedLevelsOnly();
    const qint64 timestamp = sACNManager::elapsed();

    // Mark approx timestamp of compare level changes
    for (size_t i = 0; i < newLevels.size(); ++i)
    {
        if (newLevels[i] != m_compareLevels[i]) m_compareTimestamp[i] = timestamp;
    }

    // Swap and update
    std::swap(m_compareLevels, newLevels);
    updateUniverseCompare();
}

void UniverseDisplay::timerEvent(QTimerEvent * ev)
{
    if (ev->timerId() == m_compareTimer)
    {
        updateUniverseCompare();
    }
}

void UniverseDisplay::updateCellHeight()
{
    m_cellHeight = m_showChannelPriority ? (18 * 2) : 18;
    if (m_compareListener) m_cellHeight += 18;
}

void UniverseDisplay::updateUniverseCompare()
{
    const Preferences & pref = Preferences::Instance();
    const qint64 nowElapsed = sACNManager::elapsed();

    // Compare slots if the level has been static for long enough
    for (int i = 0; i < m_sources.count(); ++i)
    {
        QString cellText(pref.GetFormattedValue(m_sources[i].level));
        cellText.append('\n');
        cellText.append(pref.GetFormattedValue(m_compareLevels[i]));

        if ((m_compareTimestamp[i] + m_stableCompareTime) < nowElapsed)
        {
            // Set the cell colours for differences
            if (m_sources[i].level > m_compareLevels[i])
            {
                setCellColor(i, flickerHigherColor());
            }
            else if (m_sources[i].level < m_compareLevels[i])
            {
                setCellColor(i, flickerLowerColor());
            }
        }

        setCellValue(i, cellText);
    }
    update();
}

void UniverseDisplay::updateUniverseCompareTimer()
{
    // Reset timer
    if (m_compareTimer != 0)
    {
        killTimer(m_compareTimer);
        m_compareTimer = 0;
    }

    // Start looking for static out-of-sync levels if appropriate
    if (m_compareListener) m_compareTimer = startTimer(static_cast<int>(m_stableCompareTime / 4));
}

void UniverseDisplay::setFlickerFinder(bool on)
{
    if (!m_listener) return;

    if (!on && !m_flickerFinder) return;

    m_flickerFinder = on;
    if (on)
    {
        // Can't do both
        setCompareToUniverse(NO_UNIVERSE);

        m_compareLevels = m_listener->mergedLevelsOnly();
        m_compareDifference.fill(0);
        levelsChanged();
    }
    else
    {
        levelsChanged();
    }
    update();

    emit flickerFinderChanged();
}

void UniverseDisplay::setCompareToUniverse(int otherUniverse)
{
    if (!m_listener) return;

    if (otherUniverse == NO_UNIVERSE)
    {
        if (getCompareToUniverse() == NO_UNIVERSE) return;

        m_compareListener.clear();
        levelsChanged();
    }
    else
    {
        // Can't do both
        setFlickerFinder(false);

        m_compareLevels.fill(-1);
        m_compareDifference.fill(0);

        setAllCellColor(Preferences::Instance().GetTheme() == Themes::LIGHT ? Qt::white : Qt::black);
        m_compareListener = sACNManager::Instance().getListener(otherUniverse);
        connect(m_compareListener.data(), &sACNListener::levelsChanged, this, &UniverseDisplay::compareLevelsChanged);
        // Was it already running?
        if (m_compareListener->sourceCount() > 0) compareLevelsChanged();
    }

    updateUniverseCompareTimer();
    updateCellHeight();
    update();

    emit compareToUniverseChanged();
}
