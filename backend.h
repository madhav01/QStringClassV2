#ifndef BACKEND_H
#define BACKEND_H

#include <QAbstractListModel>
#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTemporaryFile>
#include <QUrl>
#include <qqmlintegration.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

class ViewportModel final : public QAbstractListModel
{
    Q_OBJECT
public:
    explicit ViewportModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setLines(QStringList lines);

private:
    QStringList m_lines;
};

struct DocumentSnapshot
{
    bool isLarge = false;
    QString smallText;
    QString filePath;
    qint64 byteSize = 0;
    std::shared_ptr<QTemporaryFile> tempHandle;
};

class Backend : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString smallText READ smallText WRITE setSmallText NOTIFY documentChanged FINAL)
    Q_PROPERTY(bool isLargeMode READ isLargeMode NOTIFY documentChanged FINAL)
    Q_PROPERTY(QAbstractListModel *viewportModel READ viewportModel CONSTANT FINAL)
    Q_PROPERTY(double scrollFraction READ scrollFraction WRITE setScrollFraction NOTIFY
                   viewportChanged FINAL)
    Q_PROPERTY(double viewportFraction READ viewportFraction NOTIFY viewportChanged FINAL)
    Q_PROPERTY(int visibleLines READ visibleLines WRITE setVisibleLines NOTIFY viewportChanged FINAL)
    Q_PROPERTY(
        int maxVisualCols READ maxVisualCols WRITE setMaxVisualCols NOTIFY viewportChanged FINAL)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canReset READ canReset NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canClear READ canClear NOTIFY stateChanged FINAL)

    Q_PROPERTY(bool busy READ busy NOTIFY jobStateChanged FINAL)
    Q_PROPERTY(double progress READ progress NOTIFY jobStateChanged FINAL)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged FINAL)

public:
    static constexpr qint64 SmallThresholdBytes = 32 * 1024;
    static constexpr int MaxSmallHistory = 50;
    static constexpr int MaxLargeHistory = 5;

    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;

    QString smallText() const;
    void setSmallText(const QString &newText);

    bool isLargeMode() const;
    QAbstractListModel *viewportModel();

    double scrollFraction() const;
    void setScrollFraction(double fraction);
    double viewportFraction() const;

    int visibleLines() const;
    void setVisibleLines(int lines);
    int maxVisualCols() const;
    void setMaxVisualCols(int cols);

    bool canUndo() const;
    bool canRedo() const;
    bool canReset() const;
    bool canClear() const;

    bool busy() const;
    double progress() const;
    QString statusText() const;

    Q_INVOKABLE void toUpper();
    Q_INVOKABLE void toLower();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void reset();
    Q_INVOKABLE void clear();
    Q_INVOKABLE void openFile(const QUrl &fileUrl);
    Q_INVOKABLE bool handlePasteIfLarge();
    Q_INVOKABLE void pasteFromClipboard();
    Q_INVOKABLE void scrollLines(int deltaLines);
    Q_INVOKABLE void cancelOperation();

signals:
    void documentChanged();
    void viewportChanged();
    void stateChanged();
    void jobStateChanged();
    void statusChanged();

private:
    enum class CaseMode { Upper, Lower };

    void startCaseTransform(CaseMode mode);
    void applyNewSnapshot(std::shared_ptr<const DocumentSnapshot> next,
                          bool updateBaseline,
                          const QString &opSummary);
    void pushUndo(std::shared_ptr<const DocumentSnapshot> snap);
    void refreshViewport();
    void updateStatus(const QString &lastOp = QString());

    static std::shared_ptr<const DocumentSnapshot> makeSmallSnapshot(QString text);
    static std::shared_ptr<const DocumentSnapshot> writeTempSnapshotFromString(const QString &text);
    static QString cacheTemplatePath();
    static qint64 alignUtf8Start(QFile &file, qint64 pos, qint64 fileSize);
    static qint64 findLineStartBackward(QFile &file, qint64 pos);

    ViewportModel m_viewportModel;
    std::shared_ptr<const DocumentSnapshot> m_current;
    std::shared_ptr<const DocumentSnapshot> m_baseline;
    std::vector<std::shared_ptr<const DocumentSnapshot>> m_undoStack;
    std::vector<std::shared_ptr<const DocumentSnapshot>> m_redoStack;

    qint64 m_viewportOffset = 0;
    qint64 m_viewportByteSpan = 0;
    int m_visibleLines = 30;
    int m_maxVisualCols = 80;

    bool m_lastWasTyping = false;
    QElapsedTimer m_lastTypingTimer;
    std::thread m_workerThread;

    bool m_busy = false;
    double m_progress = 0.0;
    QString m_statusText;
    std::shared_ptr<std::atomic_bool> m_cancelFlag;
};

#endif // BACKEND_H
