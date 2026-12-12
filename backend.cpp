#include "backend.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QMetaObject>
#include <QPointer>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <future>
#include <thread>

namespace {
constexpr qint64 kChunkBytes = 4 * 1024 * 1024;
constexpr qint64 kViewportReadBytes = 16 * 1024;
constexpr qint64 kLineScanBackBytes = 16 * 1024;

inline bool isUtf8Continuation(unsigned char c)
{
    return (c & 0xC0u) == 0x80u;
}

inline bool isPureAscii(const char *data, qsizetype len)
{
    qsizetype i = 0;
    while (i + 8 <= len) {
        std::uint64_t word = 0;
        std::memcpy(&word, data + i, sizeof(word));
        if (word & 0x8080808080808080ULL)
            return false;
        i += 8;
    }
    while (i < len) {
        if (static_cast<unsigned char>(data[i]) >= 0x80u)
            return false;
        ++i;
    }
    return true;
}
struct ChunkResult
{
    QByteArray output;
    bool changed = false;
};
ChunkResult transformChunk(const QString &srcPath, qint64 start, qint64 end, bool toUpper)
{
    ChunkResult res;
    const qint64 len = end - start;
    if (len <= 0)
        return res;

    QFile in(srcPath);
    if (!in.open(QIODevice::ReadOnly) || !in.seek(start))
        return res;
    QByteArray buf = in.read(len);
    if (buf.isEmpty())
        return res;
    if (isPureAscii(buf.constData(), buf.size())) {
        char *p = buf.data();
        const qsizetype n = buf.size();
        bool changed = false;
        if (toUpper) {
            for (qsizetype i = 0; i < n; ++i) {
                const unsigned char c = static_cast<unsigned char>(p[i]);
                if (c >= 'a' && c <= 'z') {
                    p[i] = static_cast<char>(c - 32);
                    changed = true;
                }
            }
        } else {
            for (qsizetype i = 0; i < n; ++i) {
                const unsigned char c = static_cast<unsigned char>(p[i]);
                if (c >= 'A' && c <= 'Z') {
                    p[i] = static_cast<char>(c + 32);
                    changed = true;
                }
            }
        }
        res.output = std::move(buf);
        res.changed = changed;
        return res;
    }
    const QString decoded = QString::fromUtf8(buf);
    const QString converted = toUpper ? decoded.toUpper() : decoded.toLower();
    res.changed = (converted != decoded);
    res.output = res.changed ? converted.toUtf8() : std::move(buf);
    return res;
}
QString formatByteCount(qint64 bytes)
{
    const QLocale loc;
    if (bytes < 1024)
        return loc.toString(bytes) + QStringLiteral(" B");
    if (bytes < 1024LL * 1024)
        return QStringLiteral("%1 KiB").arg(bytes / 1024.0, 0, 'f', 1);
    if (bytes < 1024LL * 1024 * 1024)
        return QStringLiteral("%1 MiB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 2);
    return QStringLiteral("%1 GiB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}
QStringList sliceVisualLines(const QByteArray &utf8, int maxRows, int maxCols, qint64 &consumedBytes)
{
    QStringList out;
    out.reserve(maxRows);

    const char *p = utf8.constData();
    const qint64 n = utf8.size();
    qint64 i = 0;

    while (i < n && out.size() < maxRows) {
        qint64 lineStart = i;
        int cols = 0;
        bool hitNewline = false;

        while (i < n) {
            const unsigned char b = static_cast<unsigned char>(p[i]);
            if (b == '\n') {
                hitNewline = true;
                break;
            }
            //Count UTF-8 codepoint starta so multi-byte chracters are never splite mid-sequence
            if (!isUtf8Continuation(b)) {
                if (cols >= maxCols) {
                    break;
                }
                ++cols;
            }
            ++i;
        }
        qint64 slicelen = i - lineStart;
        if (slicelen > 0 && p[lineStart + slicelen - 1] == '\r')
            --slicelen;
        out.append(QString::fromUtf8(p + lineStart, static_cast<qsizetype>(slicelen)));
        if (hitNewline)
            ++i;
    }
    consumedBytes = i;
    return out;
}
} // namespace

ViewportModel::ViewportModel(QObject *parent)
    : QAbstractListModel(parent)
{}

int ViewportModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_lines.size());
}
QVariant ViewportModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_lines.size())
        return {};
    if (role == Qt::DisplayRole)
        return m_lines.at(index.row());
    return {};
}
QHash<int, QByteArray> ViewportModel::roleNames() const
{
    return {{Qt::DisplayRole, "lineText"}};
}
void ViewportModel::setLines(QStringList lines)
{
    if (lines.size() == m_lines.size() && !m_lines.isEmpty()) {
        m_lines = std::move(lines);
        emit dataChanged(index(0), index(static_cast<int>(m_lines.size()) - 1), {Qt::DisplayRole});
        return;
    }
    beginResetModel();
    m_lines = std::move(lines);
    endResetModel();
}
Backend::Backend(QObject *parent)
    : QObject{parent}
    , m_current(makeSmallSnapshot(QString()))
    , m_baseline(m_current)
{
    updateStatus(QStringLiteral("Ready"));
}
Backend::~Backend()
{
    cancelOperation();
    if (m_workerThread.joinable())
        m_workerThread.join();
}
QString Backend::smallText() const
{
    return m_current->isLarge ? QString() : m_current->smallText;
}
void Backend::setSmallText(const QString &newText)
{
    if (m_busy || m_current->isLarge)
        return;
    if (newText == m_current->smallText)
        return;
    if (newText.size() > SmallThresholdBytes / 2) {
        const QByteArray utf8 = newText.toUtf8();
        if (utf8.size() > SmallThresholdBytes) {
            auto large = writeTempSnapshotFromString(newText);
            if (!large)
                return;
            m_lastWasTyping = false;
            applyNewSnapshot(std::move(large),
                             false,
                             QStringLiteral("Switched to virtualized mode"));
            return;
        }
    }

    auto next = makeSmallSnapshot(newText);
    const bool coaleasce = m_lastWasTyping && m_lastTypingTimer.isValid()
                           && m_lastTypingTimer.elapsed() < 1000 && !m_undoStack.empty();
    if (!coaleasce)
        pushUndo(m_current);

    m_redoStack.clear();
    m_current = std::move(next);
    m_lastWasTyping = true;
    m_lastTypingTimer.restart();

    emit documentChanged();
    emit stateChanged();
    updateStatus();
}
bool Backend::isLargeMode() const
{
    return m_current->isLarge;
}
QAbstractListModel *Backend::viewportModel()
{
    return &m_viewportModel;
}
double Backend::scrollFraction() const
{
    if (!m_current->isLarge || m_current->byteSize <= m_viewportByteSpan)
        return 0.0;
    const qint64 maxOffset = m_current->byteSize - m_viewportByteSpan;
    return std::clamp(static_cast<double>(m_viewportOffset) / static_cast<double>(maxOffset),
                      0.0,
                      1.0);
}
void Backend::setScrollFraction(double fraction)
{
    if (!m_current->isLarge || m_current->byteSize <= 0)
        return;
    const double clamped = std::clamp(fraction, 0.0, 1.0);
    const qint64 maxOffset = std::max<qint64>(0,
                                              m_current->byteSize
                                                  - std::max<qint64>(1, m_viewportByteSpan));
    const qint64 target = static_cast<qint64>(clamped * static_cast<double>(maxOffset));

    QFile f(m_current->filePath);
    if (!f.open(QIODevice::ReadOnly))
        return;

    const qint64 aligned
        = (target == 0) ? 0
                        : findLineStartBackward(f, alignUtf8Start(f, target, m_current->byteSize));
    if (aligned == m_viewportOffset)
        return;

    m_viewportOffset = aligned;
    refreshViewport();
}
double Backend::viewportFraction() const
{
    if (!m_current->isLarge || m_current->byteSize <= 0)
        return 1.0;
    return std::clamp(static_cast<double>(m_viewportByteSpan)
                          / static_cast<double>(m_current->byteSize),
                      0.03,
                      1.0);
}
int Backend::visibleLines() const
{
    return m_visibleLines;
}

void Backend::setVisibleLines(int lines)
{
    const int clamped = std::clamp(lines, 5, 200);
    if (clamped == m_visibleLines)
        return;
    m_visibleLines = clamped;
    if (m_current->isLarge)
        refreshViewport();
}

int Backend::maxVisualCols() const
{
    return m_maxVisualCols;
}

void Backend::setMaxVisualCols(int cols)
{
    const int clamped = std::clamp(cols, 20, 500);
    if (clamped == m_maxVisualCols)
        return;
    m_maxVisualCols = clamped;
    if (m_current->isLarge)
        refreshViewport();
}

bool Backend::canUndo() const
{
    return !m_busy && !m_undoStack.empty();
}
bool Backend::canRedo() const
{
    return !m_busy && !m_redoStack.empty();
}
bool Backend::canReset() const
{
    return !m_busy && m_current.get() != m_baseline.get();
}
bool Backend::canClear() const
{
    return !m_busy && m_current->byteSize > 0;
}

bool Backend::busy() const
{
    return m_busy;
}
double Backend::progress() const
{
    return m_progress;
}
QString Backend::statusText() const
{
    return m_statusText;
}
void Backend::toUpper()
{
    startCaseTransform(CaseMode::Upper);
}
void Backend::toLower()
{
    startCaseTransform(CaseMode::Lower);
}
void Backend::undo()
{
    if (!canUndo())
        return;
    m_lastWasTyping = false;
    m_redoStack.push_back(m_current);
    m_current = m_undoStack.back();
    m_undoStack.pop_back();

    m_viewportOffset = std::min(m_viewportOffset, std::max<qint64>(0, m_current->byteSize - 1));
    emit documentChanged();
    emit stateChanged();
    refreshViewport();
    updateStatus(QStringLiteral("Undo"));
}
void Backend::redo()
{
    if (!canRedo())
        return;
    m_lastWasTyping = false;
    pushUndo(m_current);
    m_current = m_redoStack.back();
    m_redoStack.pop_back();

    m_viewportOffset = std::min(m_viewportOffset, std::max<qint64>(0, m_current->byteSize - 1));
    emit documentChanged();
    emit stateChanged();
    refreshViewport();
    updateStatus(QStringLiteral("Redo"));
}
void Backend::reset()
{
    if (!canReset())
        return;
    m_lastWasTyping = false;
    pushUndo(m_current);
    m_redoStack.clear();
    m_current = m_baseline;
    m_viewportOffset = 0;

    emit documentChanged();
    emit stateChanged();
    refreshViewport();
    updateStatus(QStringLiteral("Reset to baseline"));
}
void Backend::clear()
{
    if (!canClear())
        return;
    m_lastWasTyping = false;
    auto emptySnap = makeSmallSnapshot(QString());
    applyNewSnapshot(std::move(emptySnap), true, QStringLiteral("Cleared"));
}
void Backend::openFile(const QUrl &fileUrl)
{
    if (m_busy)
        return;

    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    QFileInfo info(localPath);
    if (!info.exists() || !info.isFile())
        return;

    m_lastWasTyping = false;
    const qint64 size = info.size();
    if (size <= SmallThresholdBytes) {
        QFile f(localPath);
        if (!f.open(QIODevice::ReadOnly))
            return;
        auto snap = makeSmallSnapshot(QString::fromUtf8(f.readAll()));
        applyNewSnapshot(std::move(snap), true, QStringLiteral("Loaded %1").arg(info.fileName()));
        return;
    }
    auto snap = std::make_shared<DocumentSnapshot>();
    snap->isLarge = true;
    snap->filePath = localPath;
    snap->byteSize = size;
    applyNewSnapshot(std::move(snap),
                     true,
                     QStringLiteral("Open %1 (zero-copy)").arg(info.fileName()));
}
bool Backend::handlePasteIfLarge()
{
    if (m_busy)
        return true;
    const QClipboard *cb = QGuiApplication::clipboard();
    if (!cb)
        return false;

    const QString clip = cb->text();
    if (clip.size() <= SmallThresholdBytes / 3 || clip.toUtf8().size() <= SmallThresholdBytes)
        return false;

    auto snap = writeTempSnapshotFromString(clip);
    if (!snap)
        return false;

    m_lastWasTyping = false;
    applyNewSnapshot(std::move(snap), m_current->byteSize == 0, QStringLiteral("Paste large text"));
    return true;
}

void Backend::pasteFromClipboard()
{
    if (m_busy)
        return;
    if (handlePasteIfLarge())
        return;

    const QClipboard *cb = QGuiApplication::clipboard();
    if (!cb)
        return;

    const QString clip = cb->text();
    if (clip.isEmpty())
        return;

    if (m_current->isLarge) {
        m_lastWasTyping = false;
        applyNewSnapshot(makeSmallSnapshot(clip), false, QStringLiteral("Pasted text"));
    } else {
        setSmallText(m_current->smallText + clip);
    }
}
void Backend::scrollLines(int deltaLines)
{
    if (!m_current->isLarge || deltaLines == 0)
        return;

    QFile f(m_current->filePath);
    if (!f.open(QIODevice::ReadOnly))
        return;

    if (deltaLines > 0) {
        if (!f.seek(m_viewportOffset))
            return;

        const QByteArray buf = f.read(kViewportReadBytes);
        qint64 consume = 0;
        sliceVisualLines(buf, deltaLines, m_maxVisualCols, consume);
        const qint64 next = std::min(m_viewportOffset + consume,
                                     std::max<qint64>(0, m_current->byteSize - 1));
        if (next != m_viewportOffset) {
            m_viewportOffset = alignUtf8Start(f, next, m_current->byteSize);
            refreshViewport();
        }
        return;
    }

    const int stepsBack = -deltaLines;
    qint64 readFrom = std::max<qint64>(0, m_viewportOffset - kLineScanBackBytes);
    if (readFrom == m_viewportOffset)
        return;
    if (readFrom > 0)
        readFrom = alignUtf8Start(f, readFrom, m_current->byteSize);
    if (readFrom >= m_viewportOffset || !f.seek(readFrom))
        return;

    const QByteArray buf = f.read(m_viewportOffset - readFrom);
    std::vector<qint64> lineStarts{0};
    const char *p = buf.constData();
    const qint64 n = buf.size();
    qint64 i = 0;
    while (i < n) {
        int cols = 0;
        while (i < n) {
            const unsigned char b = static_cast<unsigned char>(p[i]);
            if (b == '\n') {
                ++i;
                break;
            }
            if (!isUtf8Continuation(b)) {
                if (cols >= m_maxVisualCols)
                    break;
                ++cols;
            }
            ++i;
        }
        if (i < n)
            lineStarts.push_back(i);
    }
    const int idx = std::max(0, static_cast<int>(lineStarts.size()) - stepsBack);
    const qint64 next = readFrom + lineStarts[static_cast<size_t>(idx)];
    if (next != m_viewportOffset) {
        m_viewportOffset = next;
        refreshViewport();
    }
}
void Backend::cancelOperation()
{
    if (m_cancelFlag)
        m_cancelFlag->store(true, std::memory_order_relaxed);
}
void Backend::startCaseTransform(CaseMode mode)
{
    if (m_busy || m_current->byteSize == 0)
        return;
    const bool toUpper = (mode == CaseMode::Upper);
    const QString opName = toUpper ? QStringLiteral("toUpper") : QStringLiteral("toLower");

    if (!m_current->isLarge) {
        QElapsedTimer timer;
        timer.start();
        const QString result = toUpper ? m_current->smallText.toUpper()
                                       : m_current->smallText.toLower();
        if (result == m_current->smallText) {
            updateStatus(opName + QStringLiteral(": unchanged"));
            return;
        }
        m_lastWasTyping = false;
        const double us = static_cast<double>(timer.nsecsElapsed()) / 1000.0;
        applyNewSnapshot(makeSmallSnapshot(result),
                         false,
                         QStringLiteral("%1: %2 us").arg(opName).arg(us, 0, 'f', 1));
        return;
    }
    m_busy = true;
    m_progress = 0.0;
    m_cancelFlag = std::make_shared<std::atomic_bool>(false);
    emit jobStateChanged();
    emit stateChanged();
    updateStatus(opName + QStringLiteral(": running..."));

    const auto sourceSnap = m_current;
    const auto cancel = m_cancelFlag;
    const QString outTemplate = cacheTemplatePath();
    const QPointer<Backend> self(this);
    if (m_workerThread.joinable())
        m_workerThread.join();

    m_workerThread = std::thread([self, sourceSnap, toUpper, opName, cancel, outTemplate]() {
        QElapsedTimer wallTimer;
        wallTimer.start();

        auto outTemp = std::make_shared<QTemporaryFile>(outTemplate);
        if (!outTemp->open()) {
            QMetaObject::invokeMethod(
                self,
                [self, opName]() {
                    if (!self)
                        return;
                    self->m_busy = false;
                    self->m_cancelFlag.reset();
                    emit self->stateChanged();
                    self->updateStatus(opName + QStringLiteral(": failed to open temp file"));
                    emit self->jobStateChanged();
                },
                Qt::QueuedConnection);
            return;
        }

        const QString srcPath = sourceSnap->filePath;
        const qint64 totalBytes = sourceSnap->byteSize;

        std::vector<std::pair<qint64, qint64>> chunk;
        {
            QFile probe(srcPath);
            if (!probe.open(QIODevice::ReadOnly)) {
                QMetaObject::invokeMethod(
                    self,
                    [self, opName]() {
                        if (!self)
                            return;
                        self->m_busy = false;
                        self->m_cancelFlag.reset();
                        emit self->stateChanged();
                        self->updateStatus(opName + QStringLiteral(": failed to read source"));
                        emit self->jobStateChanged();
                    },
                    Qt::QueuedConnection);
                return;
            }
            qint64 pos = 0;
            while (pos < totalBytes) {
                const qint64 rawEnd = std::min(pos + kChunkBytes, totalBytes);
                const qint64 alignedEnd = (rawEnd == totalBytes)
                                              ? totalBytes
                                              : alignUtf8Start(probe, rawEnd, totalBytes);
                chunk.emplace_back(pos, alignedEnd);
                pos = alignedEnd;
            }
        }
        const size_t maxInFlight
            = std::max<size_t>(2,
                               std::min<size_t>(8,
                                                static_cast<size_t>(QThread::idealThreadCount())));
        std::vector<std::future<ChunkResult>> inFlight(maxInFlight);
        size_t nextToSubmit = 0;
        size_t nextToWrite = 0;
        bool anyChanged = false;
        qint64 byteDone = 0;
        qint64 newByteSize = 0;
        int lastPct = -1;

        while (nextToSubmit < chunk.size() && nextToSubmit < maxInFlight) {
            const auto [s, e] = chunk[nextToSubmit];
            inFlight[nextToSubmit % maxInFlight]
                = std::async(std::launch::async, transformChunk, srcPath, s, e, toUpper);
            ++nextToSubmit;
        }
        bool writeOk = true;
        while (nextToWrite < chunk.size() && !cancel->load(std::memory_order_relaxed)) {
            const size_t slot = nextToWrite % maxInFlight;
            ChunkResult chunkRes = inFlight[slot].get();
            const qint64 chunkInBytes = chunk[nextToWrite].second - chunk[nextToWrite].first;
            ++nextToWrite;

            if (nextToSubmit < chunk.size() && !cancel->load(std::memory_order_relaxed)) {
                const auto [s, e] = chunk[nextToSubmit];
                inFlight[slot]
                    = std::async(std::launch::async, transformChunk, srcPath, s, e, toUpper);
                ++nextToSubmit;
            }
            if (chunkRes.changed)
                anyChanged = true;
            if (!chunkRes.output.isEmpty()) {
                if (outTemp->write(chunkRes.output) != chunkRes.output.size()) {
                    writeOk = false;
                    cancel->store(true, std::memory_order_relaxed);
                    break;
                }
                newByteSize += chunkRes.output.size();
            }

            byteDone += chunkInBytes;
            const int ptc = std::min(99,
                                     static_cast<int>((byteDone * 100)
                                                      / std::max<qint64>(1, totalBytes)));
            if (ptc != lastPct) {
                lastPct = ptc;
                const double frac = std::min(0.99,
                                             static_cast<double>(byteDone)
                                                 / static_cast<double>(totalBytes));
                QMetaObject::invokeMethod(
                    self,
                    [self, frac]() {
                        if (!self)
                            return;
                        self->m_progress = frac;
                        emit self->jobStateChanged();
                    },
                    Qt::QueuedConnection);
            }
        }
        const bool cancelled = cancel->load(std::memory_order_relaxed);
        if (!cancelled && writeOk && !outTemp->flush())
            writeOk = false;
        const QString outPath = outTemp->fileName();
        const double elapsedMs = static_cast<double>(wallTimer.nsecsElapsed()) / 1e6;

        QMetaObject::invokeMethod(
            self,
            [self, cancelled, writeOk, anyChanged, outTemp, outPath, newByteSize, opName, elapsedMs]() {
                if (!self)
                    return;

                self->m_busy = false;
                self->m_progress = (cancelled || !writeOk) ? 0.0 : 1.0;
                self->m_cancelFlag.reset();
                if (!writeOk) {
                    emit self->stateChanged();
                    self->updateStatus(opName + QStringLiteral(": disk write failed"));
                    emit self->jobStateChanged();
                    return;
                }
                if (cancelled) {
                    emit self->stateChanged();
                    self->updateStatus(opName + QStringLiteral(": cancelled"));

                    emit self->jobStateChanged();
                    return;
                }
                if (!anyChanged) {
                    emit self->stateChanged();
                    self->updateStatus(QStringLiteral("%1: unchanged (%2 ms)")
                                           .arg(opName)
                                           .arg(elapsedMs, 0, 'f', 1));
                    emit self->jobStateChanged();
                    return;
                }

                auto next = std::make_shared<DocumentSnapshot>();
                next->isLarge = true;
                next->filePath = outPath;
                next->byteSize = newByteSize;
                next->tempHandle = outTemp;
                self->applyNewSnapshot(std::move(next),
                                       false,
                                       QStringLiteral("%1: %2 ms")
                                           .arg(opName)
                                           .arg(elapsedMs, 0, 'f', 1));
                emit self->jobStateChanged();
            },
            Qt::QueuedConnection);
    });
}
void Backend::applyNewSnapshot(std::shared_ptr<const DocumentSnapshot> next,
                               bool updateBaseline,
                               const QString &opSummary)
{
    if (updateBaseline) {
        m_baseline = next;
        m_undoStack.clear();
        m_redoStack.clear();
        m_viewportOffset = 0;
    } else {
        pushUndo(m_current);
        m_redoStack.clear();
    }

    m_current = std::move(next);
    if (!m_current->isLarge)
        m_viewportOffset = 0;
    else
        m_viewportOffset = std::min(m_viewportOffset, std::max<qint64>(0, m_current->byteSize - 1));

    emit documentChanged();
    emit stateChanged();
    refreshViewport();
    updateStatus(opSummary);
}
void Backend::pushUndo(std::shared_ptr<const DocumentSnapshot> snap)
{
    const size_t limit = snap->isLarge ? static_cast<size_t>(MaxLargeHistory)
                                       : static_cast<size_t>(MaxSmallHistory);
    while (m_undoStack.size() >= limit) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_undoStack.push_back(std::move(snap));
}
void Backend::refreshViewport()
{
    if (!m_current->isLarge) {
        m_viewportByteSpan = 0;
        m_viewportModel.setLines({});
        emit viewportChanged();
        return;
    }

    QFile f(m_current->filePath);
    if (!f.open(QIODevice::ReadOnly) || !f.seek(m_viewportOffset)) {
        m_viewportModel.setLines({});
        return;
    }

    const QByteArray window = f.read(kViewportReadBytes);
    qint64 consumed = 0;
    QStringList lines = sliceVisualLines(window, m_visibleLines, m_maxVisualCols, consumed);
    m_viewportByteSpan = std::max<qint64>(1, consumed);
    m_viewportModel.setLines(std::move(lines));
    emit viewportChanged();
}
void Backend::updateStatus(const QString &lastOp)
{
    const QString modeStr = m_current->isLarge ? QStringLiteral("Virtualized")
                                               : QStringLiteral("Interactive");
    const QString sizeStr = formatByteCount(m_current->byteSize);
    m_statusText = lastOp.isEmpty() ? QStringLiteral("%1 | %2").arg(sizeStr, modeStr)
                                    : QStringLiteral("%1 | %2 | %3").arg(sizeStr, modeStr, lastOp);
    emit statusChanged();
}
std::shared_ptr<const DocumentSnapshot> Backend::makeSmallSnapshot(QString text)
{
    auto snap = std::make_shared<DocumentSnapshot>();
    snap->isLarge = false;
    snap->byteSize = text.toUtf8().size();
    snap->smallText = std::move(text);
    return snap;
}

std::shared_ptr<const DocumentSnapshot> Backend::writeTempSnapshotFromString(const QString &text)
{
    auto temp = std::make_shared<QTemporaryFile>(cacheTemplatePath());
    if (!temp->open())
        return nullptr;
    constexpr qsizetype kBlockChars = 1024 * 1024;
    qint64 totalUtf8 = 0;
    qsizetype pos = 0;
    while (pos < text.size()) {
        qsizetype end = std::min(pos + kBlockChars, text.size());
        if (end < text.size() && text.at(end - 1).isHighSurrogate())
            --end;
        const QByteArray chunk = QStringView(text).slice(pos, end - pos).toUtf8();
        if (temp->write(chunk) != chunk.size())
            return nullptr;
        totalUtf8 += chunk.size();
        pos = end;
    }
    if (!temp->flush())
        return nullptr;
    auto snap = std::make_shared<DocumentSnapshot>();
    snap->isLarge = true;
    snap->filePath = temp->fileName();
    snap->byteSize = totalUtf8;
    snap->tempHandle = std::move(temp);
    return snap;
}

QString Backend::cacheTemplatePath()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.cache/QStringClass");
    QDir().mkpath(dir);
    return dir + QStringLiteral("/qstring_XXXXXX.txt");
}

qint64 Backend::alignUtf8Start(QFile &file, qint64 pos, qint64 fileSize)
{
    if (pos <= 0 || pos >= fileSize)
        return std::clamp<qint64>(pos, 0, fileSize);
    if (!file.seek(pos))
        return pos;

    char probe[4]{};
    const qint64 got = file.read(probe, 4);
    qint64 offset = 0;
    while (offset < got && isUtf8Continuation(static_cast<unsigned char>(probe[offset])))
        ++offset;
    return std::min(pos + offset, fileSize);
}

qint64 Backend::findLineStartBackward(QFile &file, qint64 pos)
{
    if (pos <= 0)
        return 0;
    const qint64 scanFrom = std::max<qint64>(0, pos - kLineScanBackBytes);
    if (!file.seek(scanFrom))
        return pos;

    const QByteArray slice = file.read(pos - scanFrom);
    const qsizetype nl = slice.lastIndexOf('\n');
    if (nl >= 0)
        return scanFrom + nl + 1;
    return scanFrom;
}