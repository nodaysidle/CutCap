#include "backend.h"

#include "cliplistmodel.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

// ffmpeg logs its banner, the input dump and the progress bar to the same stream as its errors, so
// a failure message has to pick the line that says what went wrong instead of showing the whole tail.
static QString exportErrorReason(const QString &stderrTail) {
    static const QRegularExpression problem(QStringLiteral(
        "error|invalid|failed|unable|unknown|not found|no such file|no space|denied|unsupported"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression breaks(QStringLiteral("[\\r\\n]+"));
    const QStringList lines = stderrTail.split(breaks, Qt::SkipEmptyParts);
    for (int i = lines.size() - 1; i >= 0; --i) {
        if (problem.match(lines.at(i)).hasMatch())
            return lines.at(i).trimmed();
    }
    for (int i = lines.size() - 1; i >= 0; --i) {
        if (!lines.at(i).trimmed().isEmpty())
            return lines.at(i).trimmed();
    }
    return {};
}

Backend::Backend(QObject *parent) : QObject(parent) {
    m_clipModel = new ClipListModel(this, this);

    m_playbackTimer.setInterval(16);
    m_playbackTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_playbackTimer, &QTimer::timeout, this, [this] {
        const double elapsedSec = m_playbackClock.restart() / 1000.0;
        // A playing media lane is the master clock; the timer only drives gaps, images and titles.
        if (!m_playing || clockLane() != QLatin1String("timer"))
            return;
        const double total = m_project.totalDurationSec();
        const double next = m_playheadSec + elapsedSec;
        if (total <= 0.0 || next >= total) {
            setPlaying(false);
            setPlayheadSec(0.0);
        } else {
            advancePlayhead(next);
        }
    });

    connect(this, &Backend::playheadChanged, this, &Backend::previewStateChanged);
    connect(this, &Backend::previewChanged, this, &Backend::previewStateChanged);
    connect(this, &Backend::timelineChanged, this, [this] {
        emit previewStateChanged();
        refreshLanes();
        refreshActiveTexts(true);
    });

    refreshCapabilities();

    // Thumbnails, filmstrips and temporary subtitle files pile up in the cache; sweep them once at
    // start, off the GUI thread. Preview files for a project are regenerated if they are gone.
    (void)QtConcurrent::run([] { MediaEngine::pruneCache(MediaEngine::cacheDir()); });

    connect(&m_exportProcess, &QProcess::readyReadStandardError, this, [this] {
        const QString chunk = QString::fromUtf8(m_exportProcess.readAllStandardError());
        m_exportStderrTail = (m_exportStderrTail + chunk).right(2048);
        const QRegularExpression timeRe(R"(time=(\d+):(\d+):(\d+\.\d+))");
        auto it = timeRe.globalMatch(chunk);
        while (it.hasNext()) {
            const auto m = it.next();
            const double sec = m.captured(1).toInt() * 3600.0 + m.captured(2).toInt() * 60.0 + m.captured(3).toDouble();
            const double total = std::max(0.5, m_project.totalDurationSec());
            m_exportProgress = std::clamp(sec / total, 0.0, 0.99);
            emit exportStateChanged();
        }
    });

    connect(&m_exportProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_exportStage.reset();
        if (!m_exportTempAss.isEmpty())
            QFile::remove(m_exportTempAss);
        emit exportStateChanged();
        fail(m_exportProcess.errorString());
        emit exportFinished(false, m_exportProcess.errorString());
    });

    connect(&m_exportProcess, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (!m_exportTempAss.isEmpty()) {
            QFile::remove(m_exportTempAss);
            m_exportTempAss.clear();
        }
        QString saveError;
        const bool ok = !m_exportCancelled && code == 0 && status == QProcess::NormalExit &&
                        m_exportStage && MediaEngine::commitExport(*m_exportStage, m_exportOutputPath, &saveError);
        m_exportStage.reset();
        m_exportProgress = ok ? 1.0 : 0.0;
        emit exportStateChanged();
        if (ok) {
            setStatus("Exported: " + m_exportOutputPath);
            emit exportFinished(true, "Saved to " + m_exportOutputPath);
        } else if (m_exportCancelled) {
            m_exportCancelled = false;
            setStatus("Export cancelled");
            emit exportFinished(false, "cancelled");
        } else {
            m_exportStderrTail += QString::fromUtf8(m_exportProcess.readAllStandardError());
            const QString reason = saveError.isEmpty() ? exportErrorReason(m_exportStderrTail) : saveError;
            const QString err = reason.isEmpty() ? QString("ffmpeg exited with code %1").arg(code) : reason;
            fail("Export failed: " + err);
            emit exportFinished(false, err);
        }
    });

    connect(&m_voiceoverProcess, &QProcess::finished, this, [this](int, QProcess::ExitStatus) {
        emit voiceoverStateChanged();
        if (!QFileInfo::exists(m_voiceoverPath) || QFileInfo(m_voiceoverPath).size() <= 1024) {
            setStatus("Voiceover recording cancelled or empty");
            return;
        }
        const QString path = m_voiceoverPath;
        const double startSec = m_voiceoverStartSec;
        importAssetAsync(path, [this, startSec](const QString &assetId) {
            if (assetId.isEmpty())
                return; // the import already reported the reason; leave the timeline untouched
            if (!addAssetToTimeline(assetId, 2, startSec).isEmpty())
                setStatus("Voiceover recorded & added to Audio track");
        });
    });
}

Backend::~Backend() {
    if (m_exportProcess.state() != QProcess::NotRunning) {
        m_exportProcess.kill();
        m_exportProcess.waitForFinished(1000);
    }
    if (m_voiceoverProcess.state() != QProcess::NotRunning) {
        m_voiceoverProcess.terminate();
        m_voiceoverProcess.waitForFinished(1000);
    }
}

QString Backend::normalizeLocalPath(const QString &pathOrUrl) const {
    if (pathOrUrl.startsWith("file://"))
        return QUrl(pathOrUrl).toLocalFile();
    return pathOrUrl;
}

QString Backend::nextId(const QString &prefix) {
    return QString("%1_%2_%3").arg(prefix).arg(QDateTime::currentMSecsSinceEpoch() % 100000).arg(m_idCounter++);
}

// Continuous edits (slider drags, typing) of the same property share one undo step: a snapshot is
// only taken when the merge key changes or the property has been idle for a second.
void Backend::pushUndo(const QString &mergeKey) {
    const bool merge = !mergeKey.isEmpty() && mergeKey == m_undoMergeKey && !m_undoStack.isEmpty() &&
                       m_undoMergeClock.isValid() && m_undoMergeClock.elapsed() < 1000;
    m_undoMergeKey = mergeKey;
    m_undoMergeClock.start();
    if (!merge) {
        m_undoStack.append(m_project);
        if (m_undoStack.size() > 50)
            m_undoStack.removeFirst();
    }
    m_redoStack.clear();
    m_dirty = true;
    emit projectChanged();
}

void Backend::setStatus(const QString &msg) {
    m_statusMessage = msg;
    emit statusChanged();
}

void Backend::fail(const QString &msg) {
    m_statusMessage = msg;
    emit statusChanged();
    emit errorOccurred(msg);
}

QString Backend::laneName(Lane lane) {
    switch (lane) {
    case Lane::Base: return QStringLiteral("base");
    case Lane::Overlay: return QStringLiteral("overlay");
    case Lane::Audio: return QStringLiteral("audio");
    }
    return {};
}

Backend::Lane Backend::laneFromName(const QString &name) {
    if (name == QLatin1String("base"))
        return Lane::Base;
    if (name == QLatin1String("overlay"))
        return Lane::Overlay;
    return Lane::Audio;
}

void Backend::setPlayheadSec(double sec) {
    const double clamped = std::max(0.0, sec);
    if (std::abs(clamped - m_playheadSec) < 1e-4)
        return;
    m_playheadSec = clamped;
    emit playheadChanged();
    refreshLanes();
    refreshActiveTexts(false);
    emit seekRequested();
}

void Backend::advancePlayhead(double sec) {
    m_playheadSec = std::max(0.0, sec);
    emit playheadChanged();
    refreshLanes();
    refreshActiveTexts(false);
}

void Backend::refreshLanes() {
    bool changed = false;
    for (Lane lane : {Lane::Base, Lane::Overlay, Lane::Audio}) {
        const auto *clip = clipAtPlayhead(lane);
        const QString id = clip ? clip->id : QString();
        QString &cached = m_laneClipIds[int(lane)];
        if (cached != id) {
            cached = id;
            changed = true;
        }
    }
    if (changed)
        emit previewChanged();
}

void Backend::refreshActiveTexts(bool force) {
    QStringList ids;
    for (const auto &t : m_project.texts) {
        if (m_playheadSec >= t.startSec && m_playheadSec <= t.endSec())
            ids.append(t.id);
    }
    if (!force && ids == m_activeTextIds)
        return;
    m_activeTextIds = ids;
    emit activeTextsChanged();
}

void Backend::setPlaying(bool play) {
    if (m_playing == play)
        return;
    if (play) {
        const double total = m_project.totalDurationSec();
        if (total <= 0.0)
            return;
        if (m_playheadSec >= total - 0.01)
            setPlayheadSec(0.0);
    }
    m_playing = play;
    if (m_playing) {
        m_playbackClock.start();
        m_playbackTimer.start();
    } else {
        m_playbackTimer.stop();
    }
    emit playbackChanged();
}

void Backend::setZoomPxPerSec(double px) {
    const double next = std::clamp(px, 0.01, 240.0);
    if (std::abs(next - m_zoomPxPerSec) < 1e-6)
        return;
    m_zoomPxPerSec = next;
    emit viewChanged();
}

const TimelineClip *Backend::clipAtPlayhead(Lane lane) const {
    const TimelineClip *found = nullptr;
    for (const auto &c : m_project.clips) {
        const bool audioTrack = (c.kind == "audio" || c.track == 2);
        const bool onLane = (lane == Lane::Audio) ? audioTrack : (!audioTrack && c.track == int(lane));
        if (!onLane)
            continue;
        if (m_playheadSec >= c.timelineStartSec && m_playheadSec < c.timelineEndSec()) {
            if (!found || c.timelineStartSec >= found->timelineStartSec)
                found = &c;
        }
    }
    return found;
}

QString Backend::clockLane() const {
    for (Lane lane : {Lane::Base, Lane::Overlay}) {
        const auto *clip = clipAtPlayhead(lane);
        if (clip && clip->kind == "video")
            return laneName(lane);
    }
    if (clipAtPlayhead(Lane::Audio))
        return laneName(Lane::Audio);
    return QStringLiteral("timer");
}

static QVariantMap transformMap(const Keyframe &kf) {
    return {{"x", kf.x}, {"y", kf.y}, {"scale", kf.scale}, {"opacity", kf.opacity}, {"rotation", kf.rotation}};
}

QVariantMap Backend::laneMap(Lane lane) const {
    const auto *clip = clipAtPlayhead(lane);
    if (!clip)
        return {{"active", false}, {"clipId", QString()}, {"url", QString()}, {"isImage", false}};

    const double local = std::max(0.0, m_playheadSec - clip->timelineStartSec);
    auto map = frameMap(*clip, local);
    if (lane == Lane::Audio) {
        // Only one player drives the clock. Other simultaneous music/voice
        // clips still contribute to the mix, just as in the export graph.
        QVariantList mix;
        for (const auto &other : m_project.clips) {
            if (&other == clip || (other.kind != "audio" && other.track != 2))
                continue;
            if (m_playheadSec >= other.timelineStartSec && m_playheadSec < other.timelineEndSec())
                mix.append(frameMap(other, m_playheadSec - other.timelineStartSec));
        }
        map["mix"] = mix;
        return map;
    }
    if (clip->transitionIn == "none")
        return map;

    const auto *previous = m_project.previousVisual(*clip);
    const double duration = clip->transitionLength(previous);
    if (local >= duration)
        return map;
    const double progress = local / duration;
    map["progress"] = progress;
    map["transition"] = previous ? clip->transitionIn : "fade";
    if (previous) {
        map["volume"] = map["volume"].toDouble() * progress;
        const double extension = std::min(duration, previous->tailAvailable());
        const double tailTime = m_playheadSec - previous->timelineEndSec();
        const double lastFrame = std::max(0.0, previous->durationSec + previous->tailAvailable() - 1.0 / m_project.fps);
        auto tail = frameMap(*previous, std::min(lastFrame, previous->durationSec + tailTime));
        tail["hold"] = tailTime >= extension;
        tail["volume"] = extension > 0.01 && previous->fadeOutSec <= 0
            ? tail["volume"].toDouble() * std::clamp(1.0 - tailTime / extension, 0.0, 1.0) : 0;
        map["outgoing"] = tail;
    }
    return map;
}

QVariantMap Backend::frameMap(const TimelineClip &source, double local) const {
    const bool hasProcessed = !source.processedPath.isEmpty() && QFileInfo::exists(source.processedPath);
    const QString path = hasProcessed ? source.processedPath : source.sourcePath;
    const bool isImage = source.kind == "image" || (hasProcessed && source.processedPath.endsWith(".png"));
    double gain = std::clamp(source.volume, 0.0, 1.0);
    if (const double fade = source.fadeLength(source.fadeInSec); fade > 0)
        gain *= std::clamp(local / fade, 0.0, 1.0);
    if (const double fade = source.fadeLength(source.fadeOutSec); fade > 0)
        gain *= std::clamp((source.durationSec - local) / fade, 0.0, 1.0);

    int mediaWidth = m_project.width;
    int mediaHeight = m_project.height;
    const int assetIdx = m_project.findAssetIndex(source.assetId);
    if (assetIdx >= 0) {
        mediaWidth = m_project.assets[assetIdx].width;
        mediaHeight = m_project.assets[assetIdx].height;
    }

    return {
        {"active", true},
        {"clipId", source.id},
        {"kind", source.kind},
        {"url", QUrl::fromLocalFile(path).toString()},
        {"isImage", isImage},
        {"positionMs", isImage ? qint64(0) : qint64((local * source.speed + source.sourceInSec) * 1000.0)},
        {"volume", gain},
        {"muted", source.muted || !m_project.laneAudible(source.kind == "audio" ? 2 : source.track)},
        {"speed", source.speed},
        {"mediaWidth", mediaWidth},
        {"mediaHeight", mediaHeight},
        {"transform", transformMap(source.evaluateAt(local))},
        {"brightness", source.brightness},
        {"contrast", source.contrast},
        {"saturation", source.saturation},
        {"blur", source.blur},
        {"vignette", source.vignette},
        {"chromaKey", source.bgRemovalMode == "chromakey"},
        {"chromaColor", source.chromaColor},
        {"chromaSimilarity", source.chromaSimilarity},
        {"chromaBlend", source.chromaBlend},
    };
}

QVariantMap Backend::selectedClipTransform() const {
    const int idx = m_project.findClipIndex(m_selectedClipId);
    if (idx < 0)
        return transformMap(Keyframe{});
    const auto &clip = m_project.clips[idx];
    return transformMap(clip.evaluateAt(std::clamp(m_playheadSec - clip.timelineStartSec, 0.0, clip.durationSec)));
}

QVariantMap Backend::selectedClip() const {
    const int idx = m_project.findClipIndex(m_selectedClipId);
    if (idx < 0)
        return {};
    const auto &clip = m_project.clips.at(idx);
    auto map = clip.toJson().toVariantMap();
    const auto *previous = m_project.previousVisual(clip);
    if (clip.kind == "audio") {
        const double pictureEnd = std::max(m_project.nextTrackEndSec(0), m_project.nextTrackEndSec(1));
        if (pictureEnd >= clip.timelineStartSec + 0.2 && pictureEnd < clip.timelineEndSec())
            map["trimToPictureSec"] = pictureEnd - clip.timelineStartSec;
    }
    map["hasJoin"] = previous != nullptr;
    map["transitionLimit"] = clip.transitionLimit(previous);
    map["transitionDurationSec"] = std::min(clip.transitionDurationSec, clip.transitionLimit(previous));
    const int asset = m_project.findAssetIndex(clip.assetId);
    map["hasAudio"] = asset >= 0 ? m_project.assets.at(asset).hasAudio : clip.kind != "image";
    return map;
}

QVariantMap Backend::selectedText() const {
    const int idx = m_project.findTextIndex(m_selectedTextId);
    if (idx < 0)
        return {};
    return m_project.texts[idx].toJson().toVariantMap();
}

QVariantList Backend::assetsList() const {
    QVariantList out;
    for (const auto &a : m_project.assets)
        out.append(a.toJson().toVariantMap());
    return out;
}

int Backend::clipCount() const { return int(m_project.clips.size()); }

int Backend::textCount() const { return int(m_project.texts.size()); }

QVariantList Backend::clipsList() const {
    ++m_clipsListBuilds;
    QVariantList out;
    for (const auto &c : m_project.clips) {
        QVariantMap map = c.toJson().toVariantMap();
        const int aIdx = m_project.findAssetIndex(c.assetId);
        if (aIdx >= 0) {
            const MediaAsset &asset = m_project.assets[aIdx];
            map["thumbnailPath"] = asset.thumbnailPath;
            map["filmstripPath"] = asset.filmstripPath;
            map["filmstripFrames"] = asset.kind == "image" ? 1 : MediaEngine::kFilmstripFrames;
            map["filmstripTileWidth"] = MediaEngine::kFilmstripTileWidth;
            map["filmstripTileHeight"] = MediaEngine::kFilmstripTileHeight;
            map["hasAudio"] = asset.hasAudio;
            QVariantList peaks;
            for (double p : asset.waveformPeaks)
                peaks.append(p);
            map["waveformPeaks"] = peaks;
        }
        out.append(map);
    }
    return out;
}

QVariantList Backend::textsList() const {
    QVariantList out;
    for (const auto &t : m_project.texts)
        out.append(t.toJson().toVariantMap());
    return out;
}

QVariantList Backend::activeTexts() const {
    QVariantList out;
    for (const auto &t : m_project.texts) {
        if (m_playheadSec >= t.startSec && m_playheadSec <= t.endSec())
            out.append(t.toJson().toVariantMap());
    }
    return out;
}

QVariantList Backend::transitionPoints() const {
    // Sort by lane then start so only neighbouring clips need comparing.
    QList<TimelineClip> ordered = m_project.clips;
    std::stable_sort(ordered.begin(), ordered.end(), [](const TimelineClip &a, const TimelineClip &b) {
        return a.track == b.track ? a.timelineStartSec < b.timelineStartSec : a.track < b.track;
    });

    QVariantList out;
    for (int i = 1; i < ordered.size(); ++i) {
        const TimelineClip &first = ordered[i - 1];
        const TimelineClip &second = ordered[i];
        if (!first.joins(second))
            continue;
        out.append(QVariantMap{{"firstId", first.id},
                               {"secondId", second.id},
                               {"track", second.track},
                               {"timeSec", second.timelineStartSec},
                               {"kind", second.transitionIn},
                               {"spacingSec", std::min(first.durationSec, second.durationSec)},
                               {"durationSec", std::min(second.transitionDurationSec, second.transitionLimit(&first))}});
    }
    return out;
}

void Backend::setTransitionBetween(const QString &firstId, const QString &secondId,
                                   const QString &kind, double durationSec) {
    const int firstIdx = m_project.findClipIndex(firstId);
    const int secondIdx = m_project.findClipIndex(secondId);
    if (firstIdx < 0 || secondIdx < 0 || firstIdx == secondIdx)
        return;

    const TimelineClip &first = m_project.clips[firstIdx];
    const TimelineClip &second = m_project.clips[secondIdx];
    if (m_project.previousVisual(second) != &first)
        return;
    if (m_project.laneLocked(second.track)) {
        setStatus("Lane is locked");
        return;
    }

    if (kind != "none" && !TimelineClip::validTransition(kind))
        return;
    const double dur = std::clamp(durationSec, 0.1, second.transitionLimit(&first));

    pushUndo();
    m_project.clips[secondIdx].transitionIn = kind;
    m_project.clips[secondIdx].transitionDurationSec = dur;
    emit timelineChanged();
    emit previewChanged();
    setStatus(kind == "none" ? QString("Removed the transition into %1").arg(second.name)
                             : QString("%1 into %2 (%3 s)").arg(kind, second.name).arg(dur, 0, 'g', 2));
}

QVariantList Backend::lanesList() const {    QVariantList out;
    const QStringList names{"V1 main", "V2 overlay", "A1 audio"};
    for (int track = 0; track < 3; ++track) {
        out.append(QVariantMap{{"track", track},
                               {"name", names[track]},
                               {"muted", m_project.lanes[track].muted},
                               {"solo", m_project.lanes[track].solo},
                               {"locked", m_project.lanes[track].locked},
                               {"audible", m_project.laneAudible(track)}});
    }
    return out;
}

QVariantMap Backend::capabilities() const {
    return m_caps.toJson().toVariantMap();
}

// Detecting the toolchain runs several PATH and ffmpeg queries, so it happens once off the GUI thread.
void Backend::refreshCapabilities() {
    auto future = QtConcurrent::run([]() { return MediaEngine::detectCapabilities(); });
    auto *watcher = new QFutureWatcher<Capabilities>(this);
    connect(watcher, &QFutureWatcher<Capabilities>::finished, this, [this, watcher] {
        m_caps = watcher->result();
        watcher->deleteLater();
        emit capabilitiesChanged();
    });
    watcher->setFuture(future);
}

void Backend::newProject() {
    ++m_jobGeneration;
    m_undoStack.clear();
    m_redoStack.clear();
    m_project = Project();
    m_projectPath.clear();
    m_dirty = false;
    m_selectedClipIds.clear();
    m_selectedClipId.clear();
    m_selectionAnchorId.clear();
    m_selectedTextId.clear();
    setPlaying(false);
    setPlayheadSec(0.0);
    emit projectChanged();
    emit assetsChanged();
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    setStatus("New project created");
}

bool Backend::openProject(const QString &pathOrUrl) {
    const QString path = normalizeLocalPath(pathOrUrl);
    bool ok = false;
    QString err;
    Project loaded = Project::loadFromFile(path, &ok, &err);
    if (!ok) {
        fail("Failed to open project: " + err);
        return false;
    }
    ++m_jobGeneration;
    m_undoStack.clear();
    m_redoStack.clear();
    m_project = loaded;
    m_projectPath = path;
    m_dirty = false;
    m_selectedClipIds.clear();
    m_selectedClipId.clear();
    m_selectionAnchorId.clear();
    m_selectedTextId.clear();
    setPlaying(false);
    setPlayheadSec(0.0);
    emit projectChanged();
    emit assetsChanged();
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    setStatus("Opened " + QFileInfo(path).fileName());
    for (const auto &asset : m_project.assets)
        startPreviewJob(asset);
    return true;
}

bool Backend::saveProject(const QString &pathOrUrl) {
    QString path = normalizeLocalPath(pathOrUrl);
    if (path.isEmpty())
        path = m_projectPath;
    if (path.isEmpty())
        return false;
    if (!path.endsWith(".cutcap"))
        path += ".cutcap";
    QString err;
    if (!m_project.saveToFile(path, &err)) {
        fail("Failed to save project: " + err);
        return false;
    }
    m_projectPath = path;
    m_dirty = false;
    emit projectChanged();
    setStatus("Saved " + QFileInfo(path).fileName());
    return true;
}

void Backend::setProjectTitle(const QString &title) {
    if (title.trimmed().isEmpty() || title == m_project.title)
        return;
    pushUndo();
    m_project.title = title.trimmed();
    emit projectChanged();
}

void Backend::setProjectResolution(int width, int height) {
    if (width <= 0 || height <= 0)
        return;
    pushUndo();
    m_project.width = width;
    m_project.height = height;
    emit projectChanged();
}

void Backend::importMedia(const QVariantList &pathsOrUrls) {
    importMediaAt(pathsOrUrls, 0, -1.0);
}

void Backend::importSingleMedia(const QString &pathOrUrl) {
    importMedia({pathOrUrl});
}

void Backend::importAssetAsync(const QString &pathOrUrl, const std::function<void(const QString &)> &onReady) {
    const QString path = normalizeLocalPath(pathOrUrl);
    if (path.isEmpty()) {
        onReady({});
        return;
    }
    if (!QFileInfo::exists(path)) {
        fail("File not found: " + path);
        onReady({});
        return;
    }

    ++m_importing;
    emit importStateChanged();
    const int generation = m_jobGeneration;
    auto future = QtConcurrent::run([path]() -> std::pair<MediaAsset, QString> {
        QString err;
        MediaAsset asset = MediaEngine::probeMedia(path, &err);
        return {asset, err};
    });
    auto *watcher = new QFutureWatcher<std::pair<MediaAsset, QString>>(this);
    connect(watcher, &QFutureWatcher<std::pair<MediaAsset, QString>>::finished, this,
            [this, watcher, onReady, generation] {
                const auto res = watcher->result();
                watcher->deleteLater();
                --m_importing;
                emit importStateChanged();
                if (generation != m_jobGeneration) {
                    onReady({});
                    return;
                }
                if (!res.second.isEmpty()) {
                    fail(res.second);
                    onReady({});
                    return;
                }
                const MediaAsset asset = res.first;
                pushUndo();
                if (m_project.findAssetIndex(asset.id) < 0) {
                    m_project.assets.append(asset);
                    emit assetsChanged();
                }
                onReady(asset.id);
                startPreviewJob(asset);
            });
    watcher->setFuture(future);
}

void Backend::startPreviewJob(const MediaAsset &asset) {
    ++m_importing;
    emit importStateChanged();
    const int assetGeneration = m_jobGeneration;
    // Bound FFmpeg fan-out even when reopening a bin with hundreds of items.
    static const auto previews = [] {
        auto pool = std::make_unique<QThreadPool>();
        pool->setMaxThreadCount(3);
        return pool;
    }();
    auto future = QtConcurrent::run(previews.get(), [asset]() {
        MediaAsset prepared = asset;
        MediaEngine::preparePreviews(prepared);
        return prepared;
    });
    auto *watcher = new QFutureWatcher<MediaAsset>(this);
    connect(watcher, &QFutureWatcher<MediaAsset>::finished, this, [this, watcher, assetId = asset.id, assetGeneration] {
        const MediaAsset prepared = watcher->result();
        watcher->deleteLater();
        --m_importing;
        emit importStateChanged();
        if (assetGeneration != m_jobGeneration)
            return;
        const int idx = m_project.findAssetIndex(assetId);
        if (idx < 0)
            return;
        m_project.assets[idx].thumbnailPath = prepared.thumbnailPath;
        m_project.assets[idx].filmstripPath = prepared.filmstripPath;
        m_project.assets[idx].waveformPeaks = prepared.waveformPeaks;
        emit assetsChanged();
        // Clips carry their asset's previews, so the timeline model has to be rebuilt as well.
        emit timelineChanged();
    });
    watcher->setFuture(future);
}

// Probe in selection order, including files already in the bin. Publish the entire
// sequence as one timeline edit so a long drop doesn't rebuild the view for every cut.
struct Backend::ImportChain {
    QStringList queue;
    QStringList ready;
    double start = -1;
    int track = 0;
    int generation = 0;
};

void Backend::importMediaAt(const QVariantList &pathsOrUrls, int track, double atSec) {
    auto chain = std::make_shared<ImportChain>();
    chain->generation = m_jobGeneration;
    chain->track = track == 1 ? 1 : 0;
    chain->start = atSec;
    for (const auto &v : pathsOrUrls)
        chain->queue.append(v.toString());
    processImportChain(chain);
}

void Backend::processImportChain(const std::shared_ptr<ImportChain> &chain) {
    if (chain->generation != m_jobGeneration)
        return;
    while (!chain->queue.isEmpty()) {
        const QString path = normalizeLocalPath(chain->queue.takeFirst());
        if (path.endsWith(".cutcap", Qt::CaseInsensitive)) {
            if (openProject(path)) {
                chain->generation = m_jobGeneration;
                chain->ready.clear();
            }
            continue;
        }
        if (path.endsWith(".srt", Qt::CaseInsensitive)) {
            importSrtFile(path);
            continue;
        }
        // Avoid recursive callbacks for arbitrarily long runs of cached files.
        const auto absolute = QFileInfo(path).absoluteFilePath();
        auto cached = std::find_if(m_project.assets.cbegin(), m_project.assets.cend(),
                                   [&](const MediaAsset &a) { return a.path == absolute; });
        if (cached != m_project.assets.cend()) {
            chain->ready.append(cached->id);
            continue;
        }
        importAssetAsync(path, [this, chain](const QString &assetId) {
            if (!assetId.isEmpty())
                chain->ready.append(assetId);
            processImportChain(chain);
        });
        return;
    }

    // Snap only the first item on each lane. Later items abut the actual
    // preceding end, even if a nearby playhead would normally attract them.
    QHash<int, double> cursor;
    int placed = 0;
    int locked = 0;
    for (const auto &id : chain->ready) {
        const int idx = m_project.findAssetIndex(id);
        if (idx < 0)
            continue;
        const auto &asset = m_project.assets.at(idx);
        const int lane = asset.kind == "audio" ? 2 : chain->track;
        if (m_project.laneLocked(lane)) {
            ++locked;
            continue;
        }
        if (!cursor.contains(lane))
            cursor[lane] = chain->start < 0 ? m_project.nextTrackEndSec(lane) : snapTime(chain->start, lane);
        if (placed == 0)
            pushUndo();
        placeAsset(asset, lane, cursor[lane]);
        cursor[lane] = m_project.clips.constLast().timelineEndSec();
        ++placed;
    }
    if (placed) {
        emit timelineChanged();
        emit selectionChanged();
        emit previewChanged();
        setStatus(placed == 1 ? "Imported " + m_project.clips.constLast().name : QString("Added %1 clips").arg(placed));
    }
    if (locked)
        setStatus(QString("%1 kept in Media · target lane locked").arg(locked));
}

void Backend::removeAsset(const QString &assetId) {
    const int idx = m_project.findAssetIndex(assetId);
    if (idx < 0)
        return;
    for (const auto &clip : std::as_const(m_project.clips)) {
        if (clip.assetId == assetId && m_project.laneLocked(clip.track)) {
            setStatus("Unlock the lane before removing this media");
            return;
        }
    }
    pushUndo();
    const QString name = m_project.assets[idx].name;
    m_project.assets.removeAt(idx);
    for (int i = m_project.clips.size() - 1; i >= 0; --i) {
        if (m_project.clips[i].assetId == assetId)
            m_project.clips.removeAt(i);
    }
    pruneClipSelection();
    emit assetsChanged();
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    setStatus("Removed " + name);
}

// Timeline edits snap within this distance of a neighbour's edge, the playhead or zero.
static constexpr double kSnapSec = 0.15;

double Backend::snapTime(double sec, int track, const QString &ignoreClipId) const {
    double snapped = std::max(0.0, sec);
    if (snapped < kSnapSec)
        return 0.0;
    if (std::abs(snapped - m_playheadSec) < kSnapSec)
        return m_playheadSec;
    for (const auto &c : m_project.clips) {
        if (c.id == ignoreClipId || c.track != track)
            continue;
        if (std::abs(snapped - c.timelineEndSec()) < kSnapSec)
            return c.timelineEndSec();
        if (std::abs(snapped - c.timelineStartSec) < kSnapSec)
            return c.timelineStartSec;
    }
    return snapped;
}

QString Backend::addAssetToTimeline(const QString &assetId, int track, double atSec) {
    const int idx = m_project.findAssetIndex(assetId);
    if (idx < 0)
        return {};
    const MediaAsset &asset = m_project.assets.at(idx);
    const int lane = asset.kind == "audio" ? 2 : std::clamp(track, 0, 1);
    if (m_project.laneLocked(lane)) {
        setStatus("Lane is locked");
        return {};
    }
    pushUndo();
    const QString id = placeAsset(asset, lane, atSec < 0 ? m_project.nextTrackEndSec(lane) : snapTime(atSec, lane));
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    return id;
}

QString Backend::placeAsset(const MediaAsset &asset, int track, double startSec) {
    TimelineClip clip;
    clip.id = nextId("clip");
    clip.assetId = asset.id;
    clip.sourcePath = asset.path;
    clip.name = asset.name;
    clip.kind = asset.kind;
    clip.track = track;
    clip.timelineStartSec = startSec;
    clip.sourceInSec = 0.0;
    clip.durationSec = asset.durationSec;
    clip.sourceDurationSec = asset.durationSec;

    m_project.clips.append(clip);
    m_selectedClipIds = QStringList{clip.id};
    m_selectedClipId = clip.id;
    m_selectionAnchorId = clip.id;
    m_selectedTextId.clear();
    return clip.id;
}

void Backend::setLaneState(int track, const QString &key, bool value) {
    if (track < 0 || track > 2)
        return;
    pushUndo();
    LaneState &lane = m_project.lanes[track];
    if (key == "muted")
        lane.muted = value;
    else if (key == "solo")
        lane.solo = value;
    else if (key == "locked") {
        lane.locked = value;
        if (value) {
            // Drop selection from a lane that just became locked, so the inspector cannot edit it.
            QStringList kept;
            for (const QString &id : m_selectedClipIds) {
                const int idx = m_project.findClipIndex(id);
                if (idx < 0 || m_project.clips[idx].track != track)
                    kept.append(id);
            }
            if (kept.size() != m_selectedClipIds.size()) {
                m_selectedClipIds = kept;
                pruneClipSelection();
            }
        }
    }
    emit timelineChanged();
    emit previewStateChanged();
    setStatus(QString("%1 %2 %3").arg(lanesList()[track].toMap().value("name").toString(), key, value ? "on" : "off"));
}

// Live snap for a drag in progress: same rule as the commit, plus the guide position.
double Backend::previewSnap(const QString &clipId, double sec, int track) {
    const double snapped = snapTime(sec, track, clipId);
    const double guide = std::abs(snapped - std::max(0.0, sec)) > 1e-4 ? snapped : -1.0;
    if (!qFuzzyCompare(guide + 2.0, m_snapGuideSec + 2.0)) {
        m_snapGuideSec = guide;
        emit snapGuideChanged();
    }
    return snapped;
}

void Backend::clearSnapGuide() {
    if (m_snapGuideSec < 0.0)
        return;
    m_snapGuideSec = -1.0;
    emit snapGuideChanged();
}

void Backend::applyLookPreset(const QString &clipId, const QString &preset) {
    static const QMap<QString, QVariantMap> presets{
        {"neutral", {{"brightness", 0.0}, {"contrast", 1.0}, {"saturation", 1.0}, {"blur", 0.0}, {"vignette", false}}},
        {"punch", {{"brightness", 0.02}, {"contrast", 1.18}, {"saturation", 1.22}, {"blur", 0.0}, {"vignette", false}}},
        {"mono", {{"brightness", 0.0}, {"contrast", 1.12}, {"saturation", 0.0}, {"blur", 0.0}, {"vignette", false}}},
        {"warm", {{"brightness", 0.03}, {"contrast", 1.06}, {"saturation", 1.12}, {"blur", 0.0}, {"vignette", true}}},
        {"soft", {{"brightness", 0.02}, {"contrast", 0.94}, {"saturation", 0.9}, {"blur", 2.0}, {"vignette", true}}},
    };
    if (!presets.contains(preset))
        return;
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
        return;
    pushUndo();
    auto &clip = m_project.clips[idx];
    const auto values = presets.value(preset);
    clip.brightness = values.value("brightness").toDouble();
    clip.contrast = values.value("contrast").toDouble();
    clip.saturation = values.value("saturation").toDouble();
    clip.blur = values.value("blur").toDouble();
    clip.vignette = values.value("vignette").toBool();
    emit timelineChanged();
    emit previewStateChanged();
    setStatus("Look: " + preset);
}

void Backend::pruneClipSelection() {
    QStringList kept;
    for (const QString &id : m_selectedClipIds) {
        if (m_project.findClipIndex(id) >= 0 && !kept.contains(id))
            kept.append(id);
    }
    const QString primary = kept.isEmpty() ? QString() : kept.last();
    if (kept == m_selectedClipIds && primary == m_selectedClipId)
        return;
    m_selectedClipIds = kept;
    m_selectedClipId = primary;
    emit selectionChanged();
}

void Backend::selectClip(const QString &clipId) {
    if (clipId.isEmpty()) {
        clearClipSelection();
        return;
    }
    // A plain click re-anchors even when the selection set does not change, so the next
    // shift-click ranges from the clip the user just clicked.
    m_selectionAnchorId = clipId;
    if (m_selectedClipIds == QStringList{clipId} && m_selectedClipId == clipId && m_selectedTextId.isEmpty())
        return;
    m_selectedClipIds = QStringList{clipId};
    m_selectedClipId = clipId;
    m_selectedTextId.clear();
    emit selectionChanged();
    emit timelineChanged();
}

void Backend::selectClipAdditive(const QString &clipId) {
    if (clipId.isEmpty())
        return;
    if (m_selectedClipIds.contains(clipId))
        m_selectedClipIds.removeAll(clipId);
    else
        m_selectedClipIds.append(clipId);
    m_selectedClipId = m_selectedClipIds.isEmpty() ? QString() : m_selectedClipIds.last();
    m_selectionAnchorId = clipId;
    m_selectedTextId.clear();
    pruneClipSelection();
    emit selectionChanged();
    emit timelineChanged();
}

void Backend::selectClipRange(const QString &clipId) {
    const int clickedIdx = m_project.findClipIndex(clipId);
    const int anchorIdx = m_project.findClipIndex(m_selectionAnchorId);
    if (clickedIdx < 0 || anchorIdx < 0 || m_project.clips[anchorIdx].track != m_project.clips[clickedIdx].track) {
        selectClip(clipId);
        return;
    }
    const int track = m_project.clips[clickedIdx].track;
    const double anchorStart = m_project.clips[anchorIdx].timelineStartSec;
    const double clickedStart = m_project.clips[clickedIdx].timelineStartSec;
    const double from = std::min(anchorStart, clickedStart);
    const double to = std::max(anchorStart, clickedStart);

    QList<int> inRange;
    for (int i = 0; i < m_project.clips.size(); ++i) {
        const TimelineClip &c = m_project.clips[i];
        if (c.track == track && c.timelineStartSec >= from && c.timelineStartSec <= to)
            inRange.append(i);
    }
    std::sort(inRange.begin(), inRange.end(), [this](int a, int b) {
        return m_project.clips[a].timelineStartSec < m_project.clips[b].timelineStartSec;
    });

    QStringList ids;
    for (int idx : inRange)
        ids.append(m_project.clips[idx].id);
    ids.removeAll(clipId);
    ids.append(clipId);

    m_selectedClipIds = ids;
    m_selectedClipId = clipId;
    m_selectedTextId.clear();
    emit selectionChanged();
    emit timelineChanged();
}

void Backend::selectAllClips() {
    QList<int> order;
    for (int i = 0; i < m_project.clips.size(); ++i)
        order.append(i);
    std::sort(order.begin(), order.end(), [this](int a, int b) {
        const TimelineClip &ca = m_project.clips[a];
        const TimelineClip &cb = m_project.clips[b];
        return ca.track == cb.track ? ca.timelineStartSec < cb.timelineStartSec : ca.track < cb.track;
    });
    QStringList ids;
    for (int idx : order)
        ids.append(m_project.clips[idx].id);
    m_selectedClipIds = ids;
    m_selectedClipId = ids.isEmpty() ? QString() : ids.last();
    m_selectionAnchorId = m_selectedClipId;
    m_selectedTextId.clear();
    emit selectionChanged();
    emit timelineChanged();
}

void Backend::clearClipSelection() {
    if (m_selectedClipIds.isEmpty() && m_selectedClipId.isEmpty())
        return;
    m_selectedClipIds.clear();
    m_selectedClipId.clear();
    m_selectionAnchorId.clear();
    emit selectionChanged();
    emit timelineChanged();
}

void Backend::selectText(const QString &textId) {
    if (m_selectedTextId == textId && m_selectedClipId.isEmpty() && m_selectedClipIds.isEmpty())
        return;
    m_selectedTextId = textId;
    m_selectedClipId.clear();
    m_selectedClipIds.clear();
    m_selectionAnchorId.clear();
    emit selectionChanged();
    emit timelineChanged();
}

void Backend::moveClip(const QString &clipId, double newStartSec, int newTrack) {
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
        return;
    const int targetTrack = m_project.clips[idx].kind == "audio" ? 2 : std::clamp(newTrack, 0, 1);
    if (m_project.laneLocked(targetTrack)) {
        setStatus("Lane is locked");
        return;
    }
    pushUndo();
    m_project.clips[idx].timelineStartSec = snapTime(newStartSec, targetTrack, m_project.clips[idx].id);
    if (m_project.clips[idx].kind != "audio")
        m_project.clips[idx].track = std::clamp(newTrack, 0, 1);
    emit timelineChanged();
    emit previewChanged();
}

void Backend::trimClip(const QString &clipId, double newStartSec, double newDurationSec, double newSourceInSec) {
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
        return;
    pushUndo();
    auto &c = m_project.clips[idx];
    c.timelineStartSec = std::max(0.0, newStartSec);
    c.sourceInSec = c.kind == "image" ? 0 : std::clamp(newSourceInSec, 0.0, std::max(0.0, c.sourceDurationSec - 0.1 * c.speed));
    c.durationSec = std::max(0.2, newDurationSec);
    if (c.kind != "image")
        c.durationSec = std::min(c.durationSec, std::max(0.1, (c.sourceDurationSec - c.sourceInSec) / c.speed));
    emit timelineChanged();
    emit previewChanged();
}

void Backend::splitAtPlayhead() {
    auto containsPlayhead = [&](const TimelineClip &c) {
        return m_playheadSec > c.timelineStartSec + 0.1 && m_playheadSec < c.timelineEndSec() - 0.1;
    };

    // A selected clip under the playhead wins; otherwise every clip under it is split.
    QList<int> targets;
    for (int i = 0; i < m_project.clips.size(); ++i) {
        const TimelineClip &c = m_project.clips[i];
        if (containsPlayhead(c) && !m_project.laneLocked(c.track) && m_selectedClipIds.contains(c.id))
            targets.append(i);
    }
    if (targets.isEmpty()) {
        for (int i = 0; i < m_project.clips.size(); ++i) {
            const TimelineClip &c = m_project.clips[i];
            if (containsPlayhead(c) && !m_project.laneLocked(c.track))
                targets.append(i);
        }
    }
    if (targets.isEmpty()) {
        setStatus("Place playhead inside a clip to split");
        return;
    }

    pushUndo();
    QStringList rightIds;
    std::sort(targets.begin(), targets.end(), [](int a, int b) { return a > b; });
    for (int targetIdx : targets) {
        const auto right = m_project.clips[targetIdx].splitOff(m_playheadSec, nextId("clip"));
        m_project.clips.insert(targetIdx + 1, right);
        rightIds.prepend(right.id);
    }

    m_selectedClipIds = rightIds;
    m_selectedClipId = rightIds.last();
    m_selectionAnchorId = m_selectedClipId;
    m_selectedTextId.clear();
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    setStatus("Split clip at " + formatTimecode(m_playheadSec));
}

void Backend::deleteSelected(bool ripple) {
    if (!m_selectedTextId.isEmpty()) {
        const int idx = m_project.findTextIndex(m_selectedTextId);
        if (idx >= 0) {
            pushUndo();
            m_project.texts.removeAt(idx);
            m_selectedTextId.clear();
            emit timelineChanged();
            emit selectionChanged();
            emit playheadChanged();
            setStatus("Deleted text overlay");
        }
        return;
    }

    // A clip that no longer exists, or that sits on a locked lane, is not deletable.
    QList<int> indices;
    QList<TimelineClip> removed;
    for (const QString &id : m_selectedClipIds) {
        const int idx = m_project.findClipIndex(id);
        if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
            continue;
        indices.append(idx);
        removed.append(m_project.clips[idx]);
    }
    if (indices.isEmpty()) {
        if (!m_selectedClipIds.isEmpty())
            setStatus("Lane is locked");
        return;
    }

    pushUndo();
    std::sort(indices.begin(), indices.end(), [](int a, int b) { return a > b; });
    for (int idx : indices)
        m_project.clips.removeAt(idx);

    // Ripple shifts each lane by the removed time that lies before the survivor, read from the
    // original positions so two removals in front of one clip still add up.
    if (ripple) {
        for (auto &c : m_project.clips) {
            double shift = 0.0;
            for (const TimelineClip &gone : removed) {
                if (gone.track == c.track && gone.timelineStartSec < c.timelineStartSec)
                    shift += gone.durationSec;
            }
            c.timelineStartSec = std::max(0.0, c.timelineStartSec - shift);
        }
    }

    m_selectedClipIds.clear();
    m_selectedClipId.clear();
    m_selectionAnchorId.clear();
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    const int count = indices.size();
    const QString plural = count == 1 ? QString() : QStringLiteral("s");
    setStatus(ripple ? QString("Ripple deleted %1 clip%2").arg(count).arg(plural)
                     : QString("Deleted %1 clip%2").arg(count).arg(plural));
}

bool Backend::moveSelectedClips(double deltaSec, int deltaTrack) {
    if (m_selectedClipIds.isEmpty())
        return false;

    QList<int> indices;
    double minStart = std::numeric_limits<double>::max();
    int minTrack = 1;
    int maxTrack = 0;
    bool hasAudio = false;
    for (const QString &id : m_selectedClipIds) {
        const int idx = m_project.findClipIndex(id);
        if (idx < 0)
            continue;
        const TimelineClip &c = m_project.clips[idx];
        if (m_project.laneLocked(c.track)) {
            setStatus("Lane is locked");
            return false;
        }
        indices.append(idx);
        minStart = std::min(minStart, c.timelineStartSec);
        const bool audio = c.kind == "audio" || c.track == 2;
        hasAudio = hasAudio || audio;
        if (!audio) {
            minTrack = std::min(minTrack, c.track);
            maxTrack = std::max(maxTrack, c.track);
        }
    }
    if (indices.isEmpty())
        return false;

    deltaSec = std::max(deltaSec, -minStart);
    if (hasAudio)
        deltaTrack = 0;
    else
        deltaTrack = std::clamp(deltaTrack, -minTrack, 1 - maxTrack);

    for (int idx : indices) {
        if (m_project.laneLocked(m_project.clips.at(idx).track + deltaTrack)) {
            setStatus("Lane is locked");
            return false;
        }
    }

    // A click that never moved must not cost an undo step.
    if (std::abs(deltaSec) < 1e-9 && deltaTrack == 0)
        return true;

    pushUndo();
    for (int idx : indices) {
        TimelineClip &c = m_project.clips[idx];
        c.timelineStartSec = std::max(0.0, c.timelineStartSec + deltaSec);
        if (c.kind != "audio" && c.track != 2)
            c.track = std::clamp(c.track + deltaTrack, 0, 1);
    }
    emit timelineChanged();
    emit previewChanged();
    return true;
}

void Backend::updateClipProperty(const QString &clipId, const QString &key, const QVariant &value) {
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
        return;
    const auto &current = m_project.clips.at(idx);
    if (key == "track") {
        moveClip(clipId, current.timelineStartSec, value.toInt());
        return;
    }
    if (key == "transitionIn" && value.toString() != "none" && !TimelineClip::validTransition(value.toString()))
        return;
    if (key == "photoDuration" && current.kind != "image")
        return;
    pushUndo("clip:" + clipId + ":" + key);
    auto &c = m_project.clips[idx];
    if (key == "volume") c.volume = std::clamp(value.toDouble(), 0.0, 2.0);
    else if (key == "muted") c.muted = value.toBool();
    else if (key == "fadeInSec") c.fadeInSec = c.fadeLength(value.toDouble());
    else if (key == "fadeOutSec") c.fadeOutSec = c.fadeLength(value.toDouble());
    else if (key == "photoDuration") {
        const double end = c.timelineEndSec();
        c.durationSec = std::clamp(value.toDouble(), 0.2, 600.0);
        const double delta = c.timelineEndSec() - end;
        for (auto &later : m_project.clips) {
            if (later.track == c.track && later.timelineStartSec >= end - 1e-6)
                later.timelineStartSec += delta;
        }
    }
    else if (key == "speed") {
        const double oldSpeed = c.speed;
        c.speed = std::clamp(value.toDouble(), 0.25, 4.0);
        c.durationSec = std::max(0.2, c.durationSec * (oldSpeed / c.speed));
    }
    else if (key == "brightness") c.brightness = std::clamp(value.toDouble(), -0.5, 0.5);
    else if (key == "contrast") c.contrast = std::clamp(value.toDouble(), 0.5, 2.0);
    else if (key == "saturation") c.saturation = std::clamp(value.toDouble(), 0.0, 2.0);
    else if (key == "blur") c.blur = std::clamp(value.toDouble(), 0.0, 20.0);
    else if (key == "vignette") c.vignette = value.toBool();
    else if (key == "transitionIn") c.transitionIn = value.toString();
    else if (key == "transitionDurationSec") c.transitionDurationSec = std::clamp(value.toDouble(), 0.1, c.transitionLimit(m_project.previousVisual(c)));
    else if (key == "audioDenoise") c.audioDenoise = value.toBool();
    else if (key == "audioVoiceClarity") c.audioVoiceClarity = value.toBool();
    else if (key == "audioNormalize") c.audioNormalize = value.toBool();
    else if (key == "audioCompress") c.audioCompress = value.toBool();
    else if (key == "bgRemovalMode") c.bgRemovalMode = value.toString();
    else if (key == "chromaColor") c.chromaColor = sanitizedChromaColor(value.toString());
    else if (key == "chromaSimilarity") c.chromaSimilarity = std::clamp(value.toDouble(), 0.01, 0.6);
    else if (key == "chromaBlend") c.chromaBlend = std::clamp(value.toDouble(), 0.0, 0.5);

    emit timelineChanged();
    emit playheadChanged();
}

void Backend::addKeyframeAtPlayhead(const QString &clipId) {
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
        return;
    pushUndo();
    auto &c = m_project.clips[idx];
    const double local = std::clamp(m_playheadSec - c.timelineStartSec, 0.0, c.durationSec);
    Keyframe kf = c.evaluateAt(local);
    kf.timeSec = local;
    for (int i = 0; i < c.keyframes.size(); ++i) {
        if (std::abs(c.keyframes[i].timeSec - local) < 0.05) {
            c.keyframes[i] = kf;
            emit timelineChanged();
            return;
        }
    }
    c.keyframes.append(kf);
    emit timelineChanged();
    setStatus(QString("Added keyframe at %1s").arg(local, 0, 'f', 2));
}

void Backend::updateTransformAtPlayhead(const QString &clipId, double x, double y,
                                        double scale, double opacity, double rotation) {
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
        return;
    pushUndo("transform:" + clipId);
    auto &c = m_project.clips[idx];
    const double local = std::clamp(m_playheadSec - c.timelineStartSec, 0.0, c.durationSec);
    Keyframe kf{local, std::clamp(x, 0.0, 1.0), std::clamp(y, 0.0, 1.0),
                std::clamp(scale, 0.1, 3.0), std::clamp(opacity, 0.0, 1.0),
                std::clamp(rotation, -180.0, 180.0)};
    bool replaced = false;
    for (int i = 0; i < c.keyframes.size(); ++i) {
        if (std::abs(c.keyframes[i].timeSec - local) < 0.05) {
            c.keyframes[i] = kf;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        c.keyframes.append(kf);
    emit timelineChanged();
    emit playheadChanged();
}

void Backend::removeKeyframe(const QString &clipId, double timeSec) {
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0 || m_project.laneLocked(m_project.clips[idx].track))
        return;
    pushUndo();
    auto &kfs = m_project.clips[idx].keyframes;
    for (int i = 0; i < kfs.size(); ++i) {
        if (std::abs(kfs[i].timeSec - timeSec) < 0.05) {
            kfs.removeAt(i);
            break;
        }
    }
    emit timelineChanged();
    emit playheadChanged();
}

void Backend::addTextAtPlayhead(const QString &text, bool isCaption) {
    pushUndo();
    TextOverlay t;
    t.id = nextId("txt");
    t.text = text.isEmpty() ? "Title" : text;
    t.isCaption = isCaption;
    t.startSec = m_playheadSec;
    t.durationSec = 3.0;
    t.y = isCaption ? 0.84 : 0.5;
    t.fontSize = isCaption ? 38 : 48;
    m_project.texts.append(t);
    m_selectedTextId = t.id;
    m_selectedClipId.clear();
    m_selectedClipIds.clear();
    m_selectionAnchorId.clear();
    emit timelineChanged();
    emit selectionChanged();
    emit playheadChanged();
}

void Backend::updateTextProperty(const QString &textId, const QString &key, const QVariant &value) {
    const int idx = m_project.findTextIndex(textId);
    if (idx < 0)
        return;
    pushUndo("text:" + textId + ":" + key);
    auto &t = m_project.texts[idx];
    if (key == "text") t.text = value.toString();
    else if (key == "startSec") t.startSec = std::max(0.0, value.toDouble());
    else if (key == "durationSec") t.durationSec = std::max(0.2, value.toDouble());
    else if (key == "x") t.x = std::clamp(value.toDouble(), 0.05, 0.95);
    else if (key == "y") t.y = std::clamp(value.toDouble(), 0.05, 0.95);
    else if (key == "fontSize") t.fontSize = std::clamp(value.toInt(), 14, 140);
    else if (key == "color") t.color = value.toString();
    else if (key == "bgColor") t.bgColor = value.toString();
    else if (key == "bgOpacity") t.bgOpacity = std::clamp(value.toDouble(), 0.0, 1.0);
    else if (key == "bold") t.bold = value.toBool();
    emit timelineChanged();
    emit playheadChanged();
}

void Backend::moveText(const QString &textId, double newStartSec) {
    updateTextProperty(textId, "startSec", newStartSec);
}

void Backend::importSrtFile(const QString &pathOrUrl) {
    const QString path = normalizeLocalPath(pathOrUrl);
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        fail("Cannot open SRT file: " + path);
        return;
    }
    const auto items = MediaEngine::parseSrt(QString::fromUtf8(f.readAll()), true);
    if (items.isEmpty()) {
        fail("No valid captions found in " + path);
        return;
    }
    pushUndo();
    m_project.texts.append(items);
    emit timelineChanged();
    emit playheadChanged();
    setStatus(QString("Imported %1 captions from SRT").arg(items.size()));
}

void Backend::exportSrtFile(const QString &pathOrUrl) {
    QString path = normalizeLocalPath(pathOrUrl);
    if (!path.endsWith(".srt"))
        path += ".srt";
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail("Cannot write SRT file: " + path);
        return;
    }
    f.write(MediaEngine::exportSrt(m_project.texts).toUtf8());
    setStatus("Exported captions to " + QFileInfo(path).fileName());
}

void Backend::generateAutoCaptions(const QString &clipId, const QString &language) {
    if (busy()) {
        setStatus("Another background job is still running.");
        return;
    }
    int idx = m_project.findClipIndex(clipId);
    if (idx < 0 && !m_project.clips.isEmpty())
        idx = 0;
    if (idx < 0) {
        fail("Add a video or audio clip first to generate auto captions.");
        return;
    }
    const TimelineClip clip = m_project.clips[idx];
    setStatus("Generating local auto captions...");
    const int generation = m_jobGeneration;
    ++m_busyJobs;
    emit busyStateChanged();
    auto future = QtConcurrent::run([clip, language]() -> std::pair<QList<TextOverlay>, QString> {
        QString err;
        const auto cues = MediaEngine::runAutoCaptions(clip.sourcePath, language, &err, clip.sourceInSec,
                                                       clip.durationSec * clip.speed);
        return {MediaEngine::captionsForClip(cues, clip), err};
    });

    auto *watcher = new QFutureWatcher<std::pair<QList<TextOverlay>, QString>>(this);
    connect(watcher, &QFutureWatcher<std::pair<QList<TextOverlay>, QString>>::finished, this, [this, watcher, generation] {
        const auto res = watcher->result();
        watcher->deleteLater();
        --m_busyJobs;
        emit busyStateChanged();
        if (generation != m_jobGeneration)
            return; // the project this job ran for is gone
        if (!res.second.isEmpty()) {
            fail(res.second);
            return;
        }
        if (res.first.isEmpty()) {
            setStatus("No speech detected in clip.");
            return;
        }
        pushUndo();
        m_project.texts.append(res.first);
        emit timelineChanged();
        emit playheadChanged();
        setStatus(QString("Added %1 auto captions").arg(res.first.size()));
    });
    watcher->setFuture(future);
}

void Backend::toggleVoiceoverRecording() {
    if (recordingVoiceover()) {
        m_voiceoverProcess.terminate();
        setStatus("Stopping voiceover recording...");
        return;
    }
    if (!m_caps.pwRecord) {
        fail("PipeWire recorder (`pw-record` / `parec`) not found.");
        return;
    }
    m_voiceoverStartSec = m_playheadSec;
    m_voiceoverPath = MediaEngine::mediaDir() + QString("/vo_%1.wav").arg(QDateTime::currentMSecsSinceEpoch());
    const bool hasPwRecord = !QStandardPaths::findExecutable("pw-record").isEmpty();
    const QString cmd = hasPwRecord ? "pw-record" : "parec";
    QStringList args;
    // parec writes raw PCM unless told otherwise, which leaves the .wav without a header.
    if (!hasPwRecord)
        args << "--file-format=wav";
    args << m_voiceoverPath;
    m_voiceoverProcess.start(cmd, args);
    emit voiceoverStateChanged();
    setStatus("Recording voiceover... click again to stop");
}

void Backend::generateLocalTts(const QString &text) {
    if (busy()) {
        setStatus("Another background job is still running.");
        return;
    }
    if (text.trimmed().isEmpty()) {
        fail("Enter text for local TTS first.");
        return;
    }
    setStatus("Synthesizing local TTS...");
    const QString outPath = MediaEngine::mediaDir() + QString("/tts_%1.wav").arg(QDateTime::currentMSecsSinceEpoch());
    const double startSec = m_playheadSec;

    const int generation = m_jobGeneration;
    ++m_busyJobs;
    emit busyStateChanged();
    auto future = QtConcurrent::run([text, outPath]() -> QString {
        QString err;
        MediaEngine::runLocalTts(text, outPath, &err);
        return err;
    });
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, outPath, startSec, generation] {
        const QString err = watcher->result();
        watcher->deleteLater();
        --m_busyJobs;
        emit busyStateChanged();
        if (generation != m_jobGeneration)
            return; // the project this job ran for is gone
        if (!err.isEmpty()) {
            fail(err);
            return;
        }
        importAssetAsync(outPath, [this, startSec](const QString &assetId) {
            if (assetId.isEmpty())
                return; // the import already reported the reason; no clip is moved and no success status is set
            if (!addAssetToTimeline(assetId, 2, startSec).isEmpty())
                setStatus("Generated local TTS voiceover");
        });
    });
    watcher->setFuture(future);
}

void Backend::applyAiBackgroundRemoval(const QString &clipId) {
    if (busy()) {
        setStatus("Another background job is still running.");
        return;
    }
    const int idx = m_project.findClipIndex(clipId);
    if (idx < 0)
        return;
    const TimelineClip clip = m_project.clips[idx];
    const QString outPath = MediaEngine::mediaDir() + QString("/nobg_%1.png").arg(clip.id);
    setStatus("Running local AI background removal...");

    const int generation = m_jobGeneration;
    ++m_busyJobs;
    emit busyStateChanged();
    auto future = QtConcurrent::run([clip, outPath]() -> QString {
        QString err;
        MediaEngine::runAiBackgroundRemoval(clip.sourcePath, outPath, &err);
        return err;
    });
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, clipId, outPath, generation] {
        const QString err = watcher->result();
        watcher->deleteLater();
        --m_busyJobs;
        emit busyStateChanged();
        if (generation != m_jobGeneration)
            return; // the project this job ran for is gone
        if (!err.isEmpty()) {
            fail(err);
            return;
        }
        const int idx2 = m_project.findClipIndex(clipId);
        if (idx2 >= 0) {
            pushUndo();
            m_project.clips[idx2].bgRemovalMode = "ai_rembg";
            m_project.clips[idx2].processedPath = outPath;
            emit timelineChanged();
            emit previewChanged();
            setStatus("Background removed locally");
        }
    });
    watcher->setFuture(future);
}

QVariantMap Backend::estimateExport(const QString &preset, const QString &codec,
                                      const QString &resolutionPreset) const {
    int width = m_project.width;
    int height = m_project.height;
    if (resolutionPreset == "4k") {
        width = 3840;
        height = 2160;
    } else if (resolutionPreset == "vertical") {
        width = 1080;
        height = 1920;
    }

    const double durationSec = m_project.totalDurationSec();
    const Capabilities &caps = m_caps;
    const QString encoder = caps.encoderNameForCodec(codec);
    const bool codecSupported = caps.ffmpeg && caps.supportsVideoCodec(codec);

    bool hasAudio = false;
    for (const auto &c : m_project.clips) {
        if (c.kind == "image" || c.muted || c.volume <= 0.001)
            continue;
        if (!m_project.laneAudible(c.kind == "audio" ? 2 : c.track))
            continue;
        if (c.kind == "audio") {
            hasAudio = true;
            break;
        }
        const int aIdx = m_project.findAssetIndex(c.assetId);
        if (aIdx >= 0 && m_project.assets[aIdx].hasAudio) {
            hasAudio = true;
            break;
        }
    }

    // Approximate video bitrate scales with pixel area, codec efficiency, and preset CRF.
    double baseKbps1080p = 6500.0;
    if (codec == "h265")
        baseKbps1080p = 4200.0;
    else if (codec == "av1")
        baseKbps1080p = 3200.0;

    double presetFactor = 1.0;
    if (preset == "medium")
        presetFactor = 0.72;
    else if (preset == "fast")
        presetFactor = 0.55;

    const double pixelScale = (double(width) * double(height)) / (1920.0 * 1080.0);
    const double videoKbps = baseKbps1080p * pixelScale * presetFactor;
    const double audioKbps = hasAudio ? 192.0 : 0.0;
    const qint64 estimatedBytes = durationSec > 0.0 && !m_project.clips.isEmpty()
                                      ? qint64(std::llround(((videoKbps + audioKbps) * 1000.0 / 8.0) * durationSec))
                                      : 0;

    QString sizeLabel = QStringLiteral("0 MB");
    if (estimatedBytes > 0) {
        const double mb = estimatedBytes / (1024.0 * 1024.0);
        sizeLabel = mb >= 1024.0
                        ? QString("~%1 GB").arg(mb / 1024.0, 0, 'f', 2)
                        : QString("~%1 MB").arg(std::max(0.1, mb), 0, 'f', mb >= 10.0 ? 0 : 1);
    }

    return QVariantMap{
        {"durationSec", durationSec},
        {"durationLabel", formatTimecode(durationSec)},
        {"width", width},
        {"height", height},
        {"resolutionLabel", QString("%1×%2").arg(width).arg(height)},
        {"encoder", encoder},
        {"codecSupported", codecSupported},
        {"hasAudio", hasAudio},
        {"estimatedBytes", estimatedBytes},
        {"estimatedSizeLabel", sizeLabel},
    };
}

void Backend::startExport(const QString &outputPathOrUrl, const QString &preset,
                          const QString &codec, const QString &resolutionPreset) {
    if (exporting())
        return;
    if (m_project.clips.isEmpty()) {
        fail("Timeline is empty — add at least one clip before exporting.");
        return;
    }

    const Capabilities &caps = m_caps;
    if (!caps.ffmpeg) {
        fail("FFmpeg is not installed — cannot export locally.");
        return;
    }
    if (!caps.supportsVideoCodec(codec)) {
        fail(QString("FFmpeg encoder %1 is not available on this system.").arg(caps.encoderNameForCodec(codec)));
        return;
    }

    QString outPath = normalizeLocalPath(outputPathOrUrl);
    if (outPath.isEmpty())
        return;
    if (!outPath.endsWith(".mp4") && !outPath.endsWith(".mkv") && !outPath.endsWith(".mov"))
        outPath += ".mp4";

    ExportOptions opts;
    opts.preset = preset;
    opts.codec = codec;
    if (resolutionPreset == "4k") {
        opts.width = 3840;
        opts.height = 2160;
    } else if (resolutionPreset == "vertical") {
        opts.width = 1080;
        opts.height = 1920;
    } else {
        opts.width = m_project.width;
        opts.height = m_project.height;
    }

    QString stageError;
    m_exportStage = MediaEngine::stageExport(m_project, outPath, &stageError);
    if (!m_exportStage) {
        fail(stageError);
        emit exportFinished(false, stageError);
        return;
    }
    m_exportTempAss.clear();
    if (!m_project.texts.isEmpty()) {
        const QString ass = MediaEngine::cacheDir() + QString("/subs_%1.ass").arg(QDateTime::currentMSecsSinceEpoch());
        m_exportTempAss = MediaEngine::generateAssSubtitles(m_project, ass, opts.width, opts.height);
    }

    m_exportStderrTail.clear();
    m_exportCancelled = false;
    m_exportOutputPath = outPath;
    m_exportProgress = 0.0;
    const QStringList args = MediaEngine::buildExportArgs(m_project, m_exportStage->fileName(), opts, m_exportTempAss);
    setStatus("Exporting " + QFileInfo(outPath).fileName() + "...");
    m_exportProcess.start("ffmpeg", args);
    emit exportStateChanged();
}

void Backend::cancelExport() {
    if (!exporting())
        return;
    m_exportCancelled = true;
    m_exportProcess.kill();
    setStatus("Export cancelled");
}

// A snapshot taken before an asset's previews arrived holds none. They are derived from the file,
// so after swapping snapshots they are copied from the state just left, or regenerated.
void Backend::carryPreviewsFrom(const Project &previous) {
    for (MediaAsset &asset : m_project.assets) {
        const bool missing = asset.thumbnailPath.isEmpty() && asset.filmstripPath.isEmpty() &&
                             asset.waveformPeaks.isEmpty();
        if (!missing)
            continue;
        const int idx = previous.findAssetIndex(asset.id);
        if (idx >= 0 && !(previous.assets[idx].thumbnailPath.isEmpty() && previous.assets[idx].filmstripPath.isEmpty() &&
                          previous.assets[idx].waveformPeaks.isEmpty())) {
            asset.thumbnailPath = previous.assets[idx].thumbnailPath;
            asset.filmstripPath = previous.assets[idx].filmstripPath;
            asset.waveformPeaks = previous.assets[idx].waveformPeaks;
        } else {
            startPreviewJob(asset);
        }
    }
}

void Backend::undo() {
    if (m_undoStack.isEmpty())
        return;
    m_undoMergeKey.clear();
    const Project left = m_project;
    m_redoStack.append(m_project);
    m_project = m_undoStack.takeLast();
    carryPreviewsFrom(left);
    pruneClipSelection();
    m_dirty = true;
    emit projectChanged();
    emit assetsChanged();
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    setStatus("Undo");
}

void Backend::redo() {
    if (m_redoStack.isEmpty())
        return;
    m_undoMergeKey.clear();
    const Project left = m_project;
    m_undoStack.append(m_project);
    m_project = m_redoStack.takeLast();
    carryPreviewsFrom(left);
    pruneClipSelection();
    m_dirty = true;
    emit projectChanged();
    emit assetsChanged();
    emit timelineChanged();
    emit selectionChanged();
    emit previewChanged();
    setStatus("Redo");
}

void Backend::syncPlayheadFromMedia(const QString &lane, qint64 mediaPosMs) {
    if (!m_playing || lane != clockLane())
        return;
    const auto *clip = clipAtPlayhead(laneFromName(lane));
    if (!clip)
        return;
    const double next = clip->timelineStartSec + std::max(0.0, (mediaPosMs / 1000.0 - clip->sourceInSec) / clip->speed);
    // Positions reported right after a source switch or seek belong to the previous media; never run backwards.
    if (next < m_playheadSec - 0.25)
        return;
    const double total = m_project.totalDurationSec();
    if (total > 0.0 && next >= total) {
        setPlaying(false);
        setPlayheadSec(0.0);
        return;
    }
    if (std::abs(next - m_playheadSec) < 0.004)
        return;
    advancePlayhead(next);
}

void Backend::laneReachedEnd(const QString &lane) {
    if (!m_playing || lane != clockLane())
        return;
    const auto *clip = clipAtPlayhead(laneFromName(lane));
    if (!clip)
        return;
    const double end = clip->timelineEndSec();
    const double total = m_project.totalDurationSec();
    if (total > 0.0 && end >= total - 1e-3) {
        setPlaying(false);
        setPlayheadSec(0.0);
        return;
    }
    advancePlayhead(end);
}

QString Backend::formatTimecode(double sec) const {
    sec = std::max(0.0, sec);
    const int fps = std::max(1, qRound(m_project.fps));
    const qint64 ticks = qRound64(sec * fps);
    const qint64 mins = ticks / fps / 60;
    const int secs = ticks / fps % 60;
    const int frames = ticks % fps;
    return QString("%1:%2.%3")
        .arg(mins, 2, 10, QChar('0'))
        .arg(secs, 2, 10, QChar('0'))
        .arg(frames, 2, 10, QChar('0'));
}
