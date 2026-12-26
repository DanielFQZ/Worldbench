#include "BuildingAudio.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <private/qzipreader_p.h>
namespace {
QJsonObject readJson(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 32 * 1024 * 1024)
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}
} // namespace
BuildingAudio::BuildingAudio(QObject *parent) : QObject(parent), m_player(this), m_output(this) {
    m_output.setVolume(.35);
    m_player.setAudioOutput(&m_output);
    connect(&m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &) {
        m_status = "音效播放不可用";
        emit changed();
    });
}
void BuildingAudio::configure(const QStringList &sources) {
    if (sources == m_sources)
        return;
    m_sources = sources;
    m_resolved.clear();
    m_events = {};
    m_objects = {};
    m_assetRoot.clear();
    // A launcher stores vanilla audio in content-addressed objects, outside the client JAR.
    for (const auto &source : sources) {
        QFileInfo file(source);
        QDir dir = file.absoluteDir();
        auto version = readJson(dir.filePath(file.completeBaseName() + ".json"));
        QString index = version["assetIndex"].toObject()["id"].toString();
        for (int n = 0; n < 6; ++n) {
            if (QFileInfo::exists(dir.filePath("assets/indexes"))) {
                if (index.isEmpty()) {
                    auto parent = version["inheritsFrom"].toString();
                    if (!parent.isEmpty())
                        index = readJson(
                                    dir.filePath("versions/" + parent + "/" + parent + ".json"))["assetIndex"]
                                    .toObject()["id"]
                                    .toString();
                }
                QDir indexes(dir.filePath("assets/indexes"));
                auto entries = indexes.entryList({"*.json"}, QDir::Files, QDir::Time);
                if (!index.isEmpty() && QFileInfo::exists(indexes.filePath(index + ".json")))
                    entries = {index + ".json"};
                if (!entries.empty()) {
                    m_objects = readJson(indexes.filePath(entries.front()))["objects"].toObject();
                    m_assetRoot = dir.filePath("assets/objects");
                }
                break;
            }
            if (!dir.cdUp())
                break;
        }
        if (!m_assetRoot.isEmpty())
            break;
    }
    auto jsonEntry = m_objects["minecraft/sounds.json"].toObject()["hash"].toString();
    if (QRegularExpression("^[0-9a-f]{40}$").match(jsonEntry).hasMatch())
        m_events = readJson(m_assetRoot + "/" + jsonEntry.left(2) + "/" + jsonEntry);
    for (const auto &source : sources) {
        QZipReader zip(source);
        QByteArray raw;
        for (auto &entry : zip.fileInfoList())
            if (entry.filePath == "assets/minecraft/sounds.json" && entry.size <= 8 * 1024 * 1024)
                raw = zip.fileData(entry.filePath);
        auto events = QJsonDocument::fromJson(raw).object();
        for (auto it = events.begin(); it != events.end(); ++it) {
            auto e = it.value().toObject();
            if (!e["replace"].toBool() && m_events.contains(it.key())) {
                auto values = m_events[it.key()].toObject()["sounds"].toArray();
                for (auto v : e["sounds"].toArray())
                    values.append(v);
                e["sounds"] = values;
            }
            m_events[it.key()] = e;
        }
    }
}
QString BuildingAudio::soundName(const QString &event, int depth) const {
    if (depth > 8)
        return {};
    auto sounds = m_events[event]["sounds"].toArray();
    if (sounds.empty())
        return {};
    auto value = sounds[QRandomGenerator::global()->bounded(int(sounds.size()))];
    if (value.isString())
        return value.toString();
    auto object = value.toObject();
    auto name = object["name"].toString();
    return object["type"] == "event" ? soundName(name.section(':', -1), depth + 1) : name;
}
QByteArray BuildingAudio::readSound(const QString &name) {
    QString ns = name.contains(':') ? name.section(':', 0, 0) : "minecraft", id = name.section(':', -1);
    if (!QRegularExpression("^[a-z0-9_/-]+$").match(id).hasMatch() ||
        !QRegularExpression("^[a-z0-9_-]+$").match(ns).hasMatch() || id.contains(".."))
        return {};
    auto relative = "assets/" + ns + "/sounds/" + id + ".ogg";
    for (auto it = m_sources.crbegin(); it != m_sources.crend(); ++it) {
        QZipReader zip(*it);
        for (auto &info : zip.fileInfoList())
            if (info.filePath == relative && info.size > 0 && info.size <= 16 * 1024 * 1024)
                return zip.fileData(relative);
    }
    auto hash = m_objects[ns + "/sounds/" + id + ".ogg"].toObject()["hash"].toString();
    if (!QRegularExpression("^[0-9a-f]{40}$").match(hash).hasMatch())
        return {};
    QFile f(m_assetRoot + "/" + hash.left(2) + "/" + hash);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 16 * 1024 * 1024)
        return {};
    auto bytes = f.readAll();
    if (QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex() != hash.toLatin1())
        return {};
    return bytes;
}
QUrl BuildingAudio::resolve(const QStringList &sources, const QString &state, bool remove) {
    configure(sources);
    auto block = state.section('[', 0, 0).section(':', -1);
    auto action = remove ? "break" : "place";
    QString event = "block." + block + "." + action;
    if (!m_events.contains(event)) {
        QString family = "stone";
        if (block.contains("wool") || block.contains("carpet"))
            family = "wool";
        else if (block.contains("glass"))
            family = "glass";
        else if (block.contains("sand") && !block.contains("sandstone"))
            family = "sand";
        else if (block.contains("gravel"))
            family = "gravel";
        else if (block.contains("snow"))
            family = "snow";
        else if (block.contains("grass") || block.contains("leaves") || block.contains("vine") ||
                 block.contains("dirt"))
            family = "grass";
        else if (block.contains("iron") || block.contains("gold") || block.contains("copper") ||
                 block.contains("anvil"))
            family = "metal";
        else if (QRegularExpression("oak|spruce|birch|jungle|acacia|mangrove|cherry|bamboo|wood|planks|log|"
                                    "fence|chest|bookshelf|crimson|warped")
                     .match(block)
                     .hasMatch())
            family = "wood";
        event = "block." + family + "." + action;
    }
    auto name = soundName(event);
    if (m_resolved.contains(name)) {
        m_status = event;
        return m_resolved.value(name);
    }
    auto bytes = readSound(name);
    if (bytes.isEmpty() || !m_cache.isValid()) {
        m_status = "未找到本地游戏音效";
        return {};
    }
    auto key = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    auto path = m_cache.filePath(key + ".ogg");
    if (!QFileInfo::exists(path)) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()) {
            m_status = "音效缓存不可写";
            return {};
        }
    }
    m_status = event;
    auto url = QUrl::fromLocalFile(path);
    m_resolved.insert(name, url);
    return url;
}
void BuildingAudio::play(const QStringList &sources, const QString &state, bool remove) {
    auto url = resolve(sources, state, remove);
    if (url.isEmpty()) {
        emit changed();
        return;
    }
    m_last = url;
    m_player.stop();
    m_player.setSource(url);
    m_player.setPlaybackRate(remove ? 1. : .8);
    m_player.play();
    emit changed();
}
