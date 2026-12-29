#pragma once

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QStringList>
#include <QtEndian>
#include <QtZlib/zlib.h>
#include <stdexcept>
#include <vector>

namespace wb::wp_palette {

// Read only data. No script engine, JVM, class loading or deserialization hooks.
[[noreturn]] inline void invalid(const QString &s=QStringLiteral("无法识别 WorldPainter 2.22.0 工程的材质数据")) {
    throw std::runtime_error(s.toStdString());
}
inline QByteArray readFile(const QString &path,int limit) {
    QFile f(path);
    if(!QFileInfo(path).isFile() || !f.open(QIODevice::ReadOnly))
        invalid("无法打开调色板输入文件 "+QFileInfo(path).fileName());
    auto bytes=f.read(qint64(limit)+1);
    if(bytes.isEmpty() || bytes.size()>limit || !f.atEnd() || f.error()!=QFile::NoError)
        invalid("调色板输入文件为空、读取失败或超出大小限制");
    return bytes;
}
inline QByteArray inflateWorld(QByteArray input) {
    z_stream z{};
    if(inflateInit2(&z,31)!=Z_OK)invalid("无法初始化工程解压器");
    struct Stop { z_stream &z; ~Stop(){inflateEnd(&z);} } stop{z};
    z.next_in=reinterpret_cast<Bytef *>(input.data());
    z.avail_in=uInt(input.size());
    QByteArray raw;
    int status=Z_OK;
    while(status==Z_OK) {
        char buf[65536];
        z.next_out=reinterpret_cast<Bytef *>(buf);
        z.avail_out=sizeof buf;
        status=inflate(&z,Z_NO_FLUSH);
        if(raw.size()+sizeof buf-z.avail_out>128u*1024*1024)invalid("工程解压超过 128 MiB");
        raw.append(buf,sizeof buf-z.avail_out);
    }
    if(status!=Z_STREAM_END || z.avail_in)invalid("工程压缩数据损坏或截断");
    return raw;
}

// Bounded token reader for the persistent fields in a 2.22.0 stream.
// Keep handle numbers for aliases. Skip tile buffers and unrelated values.
struct Table {
    struct Field { QByteArray key; char kind; };
    struct Descriptor {
        QByteArray name;
        int parent=0;
        int flags=0;
        std::vector<Field> fields;
    };
    struct Value {
        QByteArray text;
        int descriptor=0;
        QMap<QByteArray,int> members;
        std::vector<int> elements;
    };
    QByteArray input;
    qsizetype offset=0;
    int budget=2000000;
    std::vector<Value> values{1};
    QMap<int,Descriptor> classes;
    explicit Table(QByteArray bytes):input(std::move(bytes)) {}
    const char *take(qsizetype length) {
        if(length<0 || length>input.size()-offset)invalid();
        offset+=length;
        return input.constData()+offset-length;
    }
    int byte(){return quint8(*take(1));}
    int word(){return qFromBigEndian<quint16>(take(2));}
    quint32 number(){return qFromBigEndian<quint32>(take(4));}
    QByteArray utf() {
        const int length=word();
        return QByteArray(take(length),length);
    }
    int add() {
        if(values.size()>200000)invalid("工程引用数超出调色板导入限制");
        values.emplace_back();
        return int(values.size()-1);
    }
    static int width(int c) {
        switch(c) {
        case 'Z':case 'B':return 1;
        case 'C':case 'S':return 2;
        case 'F':case 'I':return 4;
        case 'D':case 'J':return 8;
        case 'L':case '[':return 0;
        default:invalid();
        }
    }
    void annotation(int depth) {
        while(true) {
            const int kind=byte();
            if(kind==0x78)return;
            if(kind==0x77)take(byte());
            else if(kind==0x7a)take(number());
            else {--offset;item(depth+1);}
        }
    }
    int item(int depth=0) {
        if(depth>96 || --budget<0)invalid("工程对象过多或嵌套过深");
        const int tag=byte();
        if(tag==0x70)return 0;
        if(tag==0x71) {
            const quint32 n=number()-0x7e0000u;
            if(n>=values.size()-1)invalid();
            return int(n)+1;
        }
        if(tag==0x74) {
            int id=add();
            values[id].text=utf();
            return id;
        }
        if(tag==0x7c) {
            if(number())invalid();
            take(number());
            return add();
        }
        if(tag==0x72) {
            Descriptor info;
            info.name=utf();
            take(8);
            int id=add();
            info.flags=byte();
            if(!(info.flags&2) || (info.flags&~0x13))invalid();
            const int count=word();
            if(count>512)invalid();
            for(int i=0;i<count;i++) {
                char kind=char(byte());
                info.fields.push_back({utf(),kind});
                if(!width(kind))item(depth+1);
            }
            annotation(depth);
            info.parent=item(depth+1);
            if(info.parent && !classes.contains(info.parent))invalid();
            classes.insert(id,std::move(info));
            return id;
        }
        if(tag!=0x73 && tag!=0x75 && tag!=0x7e && tag!=0x76)invalid();
        const int desc=item(depth+1);
        if(!classes.contains(desc))invalid();
        const int id=add();
        values[id].descriptor=desc;
        if(tag==0x76)return id;
        if(tag==0x7e) {
            int name=item(depth+1);
            values[id].text=values[name].text;
            return id;
        }
        if(tag==0x75) {
            const QByteArray name=classes[desc].name;
            if(name.size()<2 || name[0]!='[')invalid();
            const auto count=number();
            if(int stride=width(name[1]))take(qsizetype(count)*stride);
            else {
                if(count>200000 || count>quint32(budget))invalid();
                const bool keep=name.startsWith("[Lorg.pepsoft.worldpainter.MixedMaterial") ||
                                name=="[Ljava.lang.Object;" || name=="[Ljava.lang.String;";
                for(quint32 j=0;j<count;j++) {
                    const int ref=item(depth+1);
                    if(keep)values[id].elements.push_back(ref);
                }
            }
            return id;
        }
        std::vector<int> inheritance;
        for(int n=desc;n;n=classes[n].parent) {
            if(inheritance.size()>32)invalid();
            inheritance.push_back(n);
        }
        for(auto i=inheritance.rbegin();i!=inheritance.rend();++i) {
            const auto &cl=classes.constFind(*i).value();
            const bool keep=cl.name=="org.pepsoft.worldpainter.World2" ||
                cl.name.startsWith("org.pepsoft.worldpainter.MixedMaterial") ||
                cl.name.startsWith("org.pepsoft.minecraft.Material") ||
                cl.name=="com.google.common.collect.ImmutableMap$SerializedForm";
            for(const auto &field:cl.fields) {
                if(--budget<0)invalid();
                if(int n=width(field.kind)) {
                    if(field.key=="occurrence" && n==4 && keep)values[id].members[field.key]=int(number());
                    else take(n);
                } else {
                    int ref=item(depth+1);
                    if(keep)values[id].members[field.key]=ref;
                }
            }
            if(cl.flags&1)annotation(depth);
        }
        return id;
    }
    int field(int id,const char *key) const {
        auto ref=values[id].members.value(key,-1);
        if(ref<0 || ref>=int(values.size()))invalid();
        return ref;
    }
    QString state(int material) const {
        const int identity=field(material,"identity");
        const auto name=QString::fromLatin1(values[field(identity,"name")].text);
        static const QRegularExpression block(R"(^minecraft:[a-z0-9_./-]{1,96}\z)");
        static const QRegularExpression token(R"(^[a-z0-9_-]{1,48}\z)");
        if(!block.match(name).hasMatch())invalid("工程材质名称无效");
        const int properties=field(identity,"properties");
        if(!properties)return name;
        const auto &keys=values[field(properties,"keys")].elements;
        const auto &data=values[field(properties,"values")].elements;
        if(keys.size()!=data.size() || keys.size()>24)invalid();
        QMap<QString,QString> sorted;
        for(size_t j=0;j<keys.size();++j) {
            const auto key=QString::fromLatin1(values[keys[j]].text);
            const auto value=QString::fromLatin1(values[data[j]].text);
            if(!token.match(key).hasMatch() || !token.match(value).hasMatch() || sorted.contains(key))invalid();
            sorted.insert(key,value);
        }
        QStringList parts;
        for(auto it=sorted.cbegin();it!=sorted.cend();++it)parts.append(it.key()+"="+it.value());
        return parts.empty()?name:name+"["+parts.join(",")+"]";
    }
    QMap<int,QJsonArray> materials() {
        if(number()!=0xaced0005 || !input.left(65536).contains(QByteArrayLiteral("org.pepsoft.worldpainter.wp.versiont\0\x06" "2.22.0")))
            invalid("仅支持 WorldPainter 2.22.0 的压缩工程");
        item(); // metadata
        const int world=item();
        if(offset!=input.size() || classes.value(values[world].descriptor).name!="org.pepsoft.worldpainter.World2")invalid();
        const auto &group=values[field(world,"mixedMaterials")].elements;
        if(group.size()!=96)invalid("自定义材质槽数量与 2.22.0 不符");
        QMap<int,QJsonArray> result;
        for(int i=0;i<96;i++) {
            const int entry=group[i];
            if(!entry)continue;
            const auto &rows=values[field(entry,"rows")].elements;
            if(rows.empty() || rows.size()>64)invalid();
            QJsonArray list;
            for(int row:rows) {
                const int count=values[row].members.value("occurrence");
                if(count<=0)invalid();
                list.append(QJsonObject{{"block",state(field(row,"material"))},{"weight",count}});
            }
            result.insert(i+1,list);
        }
        return result;
    }
};

inline QString builtin(QString label) {
    if(label=="Grass" || label=="BareGrass")return "grass_block";
    if(label=="Permadirt")return "coarse_dirt";
    if(label=="DeepSnow")return "snow_block";
    if(label=="Rock")return "stone"; // base constituent, see the mixture below
    if(label=="HardenedClay")return "terracotta";
    if(label=="GrassPath")return "dirt_path";
    if(label.endsWith("Clay") && label!="Clay") {
        label.chop(4);
        label.replace("Grey","Gray");
        static const QStringList dyes={"White","Orange","Magenta","LightBlue","Yellow","Lime","Pink","Gray","LightGray",
                                       "Cyan","Purple","Blue","Brown","Green","Red","Black"};
        if(!dyes.contains(label))invalid("不支持的陶瓦名称 "+label);
        label+="Terracotta";
    } else {
        static const QStringList supported={"Dirt","Podzol","Sand","RedSand","Sandstone","Stone","Cobblestone",
            "MossyCobblestone","Obsidian","Bedrock","Gravel","Clay","Netherrack","SoulSand","Mycelium","EndStone",
            "RedSandstone","Granite","Diorite","Andesite","Deepslate","Tuff","Basalt","Blackstone","Mud","Calcite"};
        if(!supported.contains(label))invalid("无法将地形直接映射为方块 "+label);
    }
    QString path;
    for(QChar ch:label) {
        if(ch.isUpper() && !path.isEmpty())path+='_';
        path+=ch.toLower();
    }
    return path;
}
inline QJsonObject parse(const QByteArray &js,const QString &worldPath) {
    // Only the ASCII declarations are needed. Comments in older files are GB18030.
    const auto data=QString::fromLatin1(js);
    auto one=[&](const QString &pattern) {
        QRegularExpression expression(pattern,QRegularExpression::MultilineOption);
        auto matches=expression.globalMatch(data);
        if(!matches.hasNext())invalid("缺少 ColorToTerrain 2.1 的参数或默认色表");
        const auto text=matches.next().captured(1);
        if(matches.hasNext())invalid("脚本中有多份参数或默认色表");
        return text;
    };
    const auto smooth=one(R"(^[ \t]*//[ \t]*script\.param\.Smooth\.default=(true|false)[ \t]*\r?$)")=="true";
    const int strength=one(R"(^[ \t]*//[ \t]*script\.param\.DenoisLevel\.default=([0-9]{1,2})[ \t]*\r?$)").toInt();
    const int slope=one(R"(^[ \t]*//[ \t]*script\.param\.BelowDegress\.default=([0-9]{1,2})[ \t]*\r?$)").toInt();
    if(strength>10 || slope>90)invalid("平滑参数或保护坡角超出范围");
    const auto literal=one(R"js(^[ \t]*var[ \t]+def[ \t]*=[ \t]*"([^"\r\n]+)"\.split\("\\n"\);[ \t]*\r?$)js");
    if(literal.size()>16384)invalid("默认色表过长");
    const auto lines=literal.split("\\n");
    if(lines.empty() || lines.size()>128)invalid("调色板应包含 1 至 128 个代表色");
    QMap<int,QJsonArray> materials;
    if(literal.contains("Custom")) {
        if(worldPath.isEmpty())invalid("该调色板包含自定义材质，请同时选择配套的 .world 工程");
        materials=Table(inflateWorld(readFile(worldPath,32<<20))).materials();
    }
    QJsonArray candidates;
    const QRegularExpression rowSyntax(R"(^([a-zA-Z][a-zA-Z0-9]{0,47})[ \t]+(\d{1,3})[ \t]+(\d{1,3})[ \t]+(\d{1,3})\z)");
    for(const auto &line:lines) {
        const auto m=rowSyntax.match(line.trimmed());
        if(!m.hasMatch())invalid(QString("调色板第 %1 行格式无效").arg(candidates.size()+1));
        const QString label=m.captured(1);
        int rgb=0;
        for(int channel=2;channel<=4;++channel) {
            int value=m.captured(channel).toInt();
            if(value>255)invalid("代表色分量超出范围");
            rgb=(rgb<<8)|value;
        }
        QJsonArray parts;
        if(label.startsWith("Custom")) {
            // Use the one-based slot name. The terrain enumeration is interrupted
            // by built-ins after slots 24 and 48, and older scripts omit some.
            const auto slot=label.mid(6).toInt();
            if(slot<1 || slot>96 || !materials.contains(slot) || label!="Custom"+QString::number(slot))
                invalid("工程缺少材质 "+label);
            parts=materials.value(slot);
        } else {
            parts.append(QJsonObject{{"block","minecraft:"+builtin(label)},{"weight",1}});
            if(label=="Rock")parts.append(QJsonObject{{"block","minecraft:cobblestone"},{"weight",1}});
        }
        QJsonObject row{{"block",parts.first().toObject()["block"].toString()},{"color",rgb},{"weight",1}};
        if(parts.size()>1)row["mixture"]=parts;
        candidates.append(row);
    }
    return {{"paletteGroup",6},{"naturalOnly",false},{"landformAware",false},{"habitatRule",-1},
            {"blend",0},{"patchSize",4},{"metric",1},{"wpOrder",true},{"smoothRadius",smooth?1:0},
            {"wpStrength",strength/10.},{"preserveSlope",slope},{"candidates",candidates}};
}
} // namespace wb::wp_palette

namespace wb {
inline bool importWpPalette(const QString &jsPath,const QString &worldPath,QJsonObject &params,QString &error) {
    try {
        auto next=wp_palette::parse(wp_palette::readFile(jsPath,1<<20),worldPath);
        params=std::move(next);
        error.clear();
        return true;
    } catch(const std::exception &e) {
        error=QString::fromUtf8(e.what());
        return false;
    }
}
} // namespace wb
