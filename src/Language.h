#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTranslator>
#include <QVariantList>

// Source strings stay in QML and the node catalogs. Only UI presentation
// uses this dictionary. Asset names, graph IDs and MCP values stay verbatim.
class Language final : public QTranslator {
    struct Pack {QString code, name, path;};
    QList<Pack> packs{{"zh-CN","简体中文",{}}};
    int index=0;
    QHash<QString,QString> strings;
    static QJsonObject read(const QString &path) {
        QFile f(path);
        if(!f.open(QIODevice::ReadOnly)||f.size()>2*1024*1024)return {};
        return QJsonDocument::fromJson(f.read(2*1024*1024)).object();
    }
public:
    explicit Language(const QDir &folder=QDir(QCoreApplication::applicationDirPath()+"/languages")) {
        // A built-in English fallback is available even in a single-exe
        // developer build. A matching file beside the program takes priority.
        auto files=folder.entryList({"*.json"},QDir::Files|QDir::NoSymLinks,QDir::Name);
        for(const QString &file:files) {
            if(packs.size()>=128)break;
            const auto path=folder.filePath(file);
            const auto pack=read(path);
            const auto code=pack.value("code").toString(),name=pack.value("name").toString().trimmed();
            if(code.isEmpty() || code.size()>35 || code=="zh-CN" || code+".json"!=file ||
               name.isEmpty() || name.size()>64 || pack.value("translations").toObject().isEmpty())continue;
            packs.push_back({code,name,path});
        }
        if(!codes().contains("en") && QFile::exists(":/languages/en.json"))
            packs.push_back({"en","English",":/languages/en.json"});
        select(QSettings().value("interface/language","zh-CN").toString(),false);
    }
    ~Language() override {QCoreApplication::removeTranslator(this);}
    QStringList codes() const {
        QStringList ids;
        for(const auto &p:packs)ids.append(p.code);
        return ids;
    }
    QVariantList menu() const {
        QVariantList items;
        for(const auto &p:packs)items.append(QVariantMap{{"code",p.code},{"name",p.name}});
        return items;
    }
    QString current() const {return packs.at(index).code;}
    bool isEmpty() const override {return strings.isEmpty();}
    QString translate(const char *,const char *source,const char *,int) const override {
        return strings.value(QString::fromUtf8(source));
    }
    bool select(const QString &code,bool persist=true) {
        const int next=int(codes().indexOf(code));
        if(next<0||next==index)return false;
        QHash<QString,QString> result;
        if(next) {
            const auto pack=read(packs[next].path);
            if(pack.value("code")!=code)return false;
            const auto entries=pack.value("translations").toObject();
            for(auto it=entries.begin();it!=entries.end();++it) {
                const auto value=it.value().toString();
                if(!value.trimmed().isEmpty() && value.size()<=8192)result.insert(it.key(),value);
            }
            if(result.isEmpty())return false;
        }
        QCoreApplication::removeTranslator(this);
        index=next;
        strings.swap(result);
        if(index)QCoreApplication::installTranslator(this);
        if(persist)QSettings().setValue("interface/language",code);
        return true;
    }
};
