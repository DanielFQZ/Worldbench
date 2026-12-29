#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QSet>
#include <algorithm>

namespace wb {
inline constexpr int lastPaletteGroup=13;
inline constexpr bool terrainPalette(int rule) {
    return rule>=7 && rule<=lastPaletteGroup;
}
// Candidate lists are explicit. Loading a pack changes samples, never membership.
inline const QStringList &blockGroup(int group) {
    static const QStringList sets[]={
        {},
        {"stone","andesite","tuff","gravel","diorite","calcite","granite","deepslate","snow_block","coarse_dirt","moss_block"},
        {"grass_block","moss_block","dirt","rooted_dirt","coarse_dirt","mud","clay","podzol","packed_mud","gravel","stone"},
        {"basalt","smooth_basalt","blackstone","tuff","deepslate","obsidian","granite","red_terracotta","brown_terracotta","red_sand","gravel"},
        {"sand","sandstone","red_sand","red_sandstone","terracotta","orange_terracotta","red_terracotta","brown_terracotta","light_gray_terracotta","packed_mud","coarse_dirt","gravel"},
        {"stone","grass_block","dirt","gravel","sand","sandstone","terracotta","red_sand","snow_block",
         "andesite","granite","diorite","basalt","clay","moss_block","mud","podzol","coarse_dirt","obsidian","red_terracotta","orange_terracotta",
         "tuff","deepslate","calcite","packed_mud","rooted_dirt","blackstone","gray_terracotta","brown_terracotta","light_gray_terracotta","red_sandstone","smooth_basalt"},
        {}, // custom entries live in the graph
        {"grass_block","moss_block","mossy_cobblestone","tuff","stone","andesite","gravel","deepslate","diorite",
         "coarse_dirt","dirt","packed_mud","mud","clay"},
        {"grass_block","moss_block","mossy_cobblestone","tuff","coarse_dirt","dirt"},
        {"grass_block","moss_block","mossy_cobblestone","tuff","stone","andesite","gravel"},
        {"stone","andesite","tuff","deepslate","diorite","calcite","mossy_cobblestone"},
        {"gravel","andesite","stone","tuff","deepslate","coarse_dirt"},
        {"dirt","coarse_dirt","rooted_dirt","packed_mud","gravel","tuff"},
        {"mud","clay","packed_mud","moss_block","grass_block","mossy_cobblestone","tuff","gravel"}
    };
    static_assert(sizeof(sets)/sizeof(sets[0])==lastPaletteGroup+1);
    return sets[std::clamp(group,0,lastPaletteGroup)];
}
inline QJsonArray paletteEntries(const QJsonObject &params) {
    const int group=params["paletteGroup"].toInt();
    if(group==6)return params["candidates"].toArray();
    QJsonArray result;
    for(const auto &name:blockGroup(group))result.append(QJsonObject{{"block","minecraft:"+name}});
    return result;
}
inline bool naturalSurface(const QString &id,bool legacy) {
    const auto path=id.section('[',0,0).section(':',-1);
    const int index=blockGroup(5).indexOf(path);
    return index>=0 && (!legacy || index<21);
}
// Mossy cobblestone is opt-in. Keep the old 21- and 32-block filters frozen.
inline bool naturalSurface(const QString &id,bool legacy,int rule) {
    const auto name=id.section('[',0,0);
    return (!legacy && terrainPalette(rule) &&
            (name=="minecraft:mossy_cobblestone" || name=="mossy_cobblestone")) || naturalSurface(id,legacy);
}
// An edit can copy the output list or pin a preset's costs. Neither
// operation opts an old graph into a larger selection of blocks.
inline bool legacyNaturalList(const QJsonObject &p) {
    const int group=p["paletteGroup"].toInt();
    return group==0 || (group==6 && p["legacyNatural"].toBool());
}
inline bool explicitHabitatRule(const QJsonObject &p) {
    return p["habitatRule"].toInt(-1)>=0 && !p["inheritedRule"].toBool();
}
enum class Habitat { Rock, Soil, Grass, Sand, Snow, Mud, Gravel, Other, Transition };
inline Habitat habitat(const QString &name,int rule=0) {
    if(terrainPalette(rule) && (name.section('[',0,0)=="minecraft:mossy_cobblestone" ||
                               name.section('[',0,0)=="mossy_cobblestone"))return Habitat::Transition;
    const auto s=name.section('[',0,0).section(':',-1);
    if(s=="snow_block")return Habitat::Snow;
    if(s=="sand" || s=="sandstone" || s=="red_sand" || s=="red_sandstone")return Habitat::Sand;
    if(s=="grass_block" || s=="moss_block")return Habitat::Grass;
    if(s=="gravel")return Habitat::Gravel;
    if(s=="mud" || s=="clay")return Habitat::Mud;
    if(s.contains("dirt") || s=="packed_mud" || s=="podzol")return Habitat::Soil;
    return naturalSurface(name,false)?Habitat::Rock:Habitat::Other;
}
// Omitted on old graphs. New terrain groups inherit their own rule.
// Once a list is edited the UI saves the effective rule separately.
inline int paletteRule(const QJsonObject &params) {
    const int rule=params["habitatRule"].toInt(-1);
    if(rule>=0)return rule;
    const int group=params["paletteGroup"].toInt();
    return group==2 || group==4 || terrainPalette(group)?group:0;
}
inline double habitatCost(Habitat type,int rule,double angle,double grass,double loose,
                          double wear,double deposit,double snow,bool shore) {
    const double cliff=std::clamp((angle-18.)/26.,0.,1.);
    const double meadow=grass*(1-cliff);
    switch(type) {
    case Habitat::Transition:return .012*cliff+.006*loose;
    case Habitat::Grass:return .045*cliff+.018*wear+.022*loose;
    case Habitat::Soil:return .018*cliff+.006*wear;
    case Habitat::Gravel:return .012*meadow+.009*(1-std::max({loose,deposit,cliff}));
    case Habitat::Rock:return .022*meadow+.006*(1-std::max(cliff,wear));
    case Habitat::Sand:return rule==4?0.:shore?.01*cliff:1.;
    case Habitat::Snow:return snow>0?.0:.035;
    case Habitat::Mud:return shore || rule==2?.018*cliff:.02;
    default:return 1.;
    }
}
} // namespace wb
