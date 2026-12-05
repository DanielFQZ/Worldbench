#pragma once
#include <QAudioOutput>
#include <QHash>
#include <QJsonObject>
#include <QMediaPlayer>
#include <QObject>
#include <QTemporaryDir>
#include <QUrl>
class BuildingAudio : public QObject {
    Q_OBJECT
  public:
    explicit BuildingAudio(QObject *parent = nullptr);
    void play(const QStringList &sources, const QString &state, bool remove);
    QUrl resolve(const QStringList &sources, const QString &state, bool remove);
    QString status() const { return m_status; }
    QUrl lastSource() const { return m_last; }
  signals:
    void changed();

  private:
    QStringList m_sources;
    QJsonObject m_events, m_objects;
    QString m_assetRoot, m_status;
    QTemporaryDir m_cache;
    QMediaPlayer m_player;
    QAudioOutput m_output;
    QUrl m_last;
    QHash<QString, QUrl> m_resolved;
    void configure(const QStringList &sources);
    QByteArray readSound(const QString &name);
    QString soundName(const QString &event, int depth = 0) const;
};
