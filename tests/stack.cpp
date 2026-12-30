#include "stack.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
#include <cstdlib>
using namespace plate;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #x);                                        \
            return EXIT_FAILURE;                                                                             \
        }                                                                                                    \
    } while (false)
int main() {
    Stack groups;
    Layer a, b, c;
    Choice one{"One", uid()}, two = one.duplicate("Two"), three{"Three", uid()}, four{"Four", uid()};
    two.frame.left = 15;
    a.choices = {one, two};
    b.choices = {three};
    c.choices = {four};
    groups.layers = {a, b, c};
    groups.program = {{one.id, {}}};
    groups.preview = {{two.id, two.frame}};
    groups.presets.append(
        {"Split", {{a.id, QStringList{two.id}}, {b.id, QStringList{three.id}}, {c.id, QStringList{}}}});
    auto grouped = groups;
    CHECK(grouped.layers[0].canGroup({one.id, two.id}));
    CHECK(!grouped.layers[0].canGroup({one.id, three.id}));
    TileGroup pair{"Pair", {one.id, two.id}};
    grouped.layers[0].groups << pair;
    grouped.layers[0].color = "#116633";
    CHECK(grouped.leaves({pair.id, two.id}) == QSet<QString>({one.id, two.id}));
    CHECK(!grouped.layers[0].canGroup({one.id, two.id}));
    Stack savedGroup;
    CHECK(savedGroup.load(grouped.save()) && savedGroup.save() == grouped.save());
    CHECK(grouped.moveTiles({pair.id}, 1, 1).isEmpty());
    CHECK(grouped.layers[0].groups.isEmpty() && grouped.layers[1].group(two.id)->id == pair.id);
    CHECK(grouped.program == groups.program && grouped.preview == groups.preview);
    CHECK(grouped.layers[0].color == "#116633" && grouped.layers[1].color.isEmpty());
    CHECK(grouped.moveTiles({two.id}, 1, 1, pair.id).isEmpty());
    CHECK(grouped.layers[1].groups.first().members == QStringList({two.id, one.id}));
    CHECK(grouped.removeTiles({one.id}).isEmpty() && grouped.layers[1].groups.isEmpty());
    CHECK(grouped.program == groups.program && grouped.preview == groups.preview);
    auto unchanged = groups.save();
    CHECK(!groups.moveTiles({one.id, uid()}, 2, 0).isEmpty());
    CHECK(!groups.moveTiles({one.id}, 2, 3).isEmpty());
    CHECK(!groups.removeTiles({three.id, uid()}).isEmpty());
    CHECK(groups.save() == unchanged);
    auto deleted = groups;
    deleted.program.prepend({three.id, two.frame});
    deleted.presets.append({"Only one", {{a.id, QStringList{one.id}}}});
    deleted.presets.append({"Both", {{a.id, QStringList{one.id}}, {b.id, QStringList{three.id}}}});
    CHECK(deleted.removeTiles({one.id, three.id}).isEmpty());
    CHECK(deleted.layers[0].choices.size() == 1 && deleted.layers[0].choices.first().source == one.source);
    CHECK(deleted.preview == groups.preview && findCue(deleted.program, three.id)->frame == two.frame);
    CHECK(deleted.presets[0].layout[a.id] == QStringList{two.id} &&
          deleted.presets[0].layout[b.id].isEmpty());
    CHECK(deleted.presets[1].layout == Layout({{a.id, QStringList{}}}));
    CHECK(!deleted.matches(deleted.presets[1].layout, deleted.program));
    deleted.take();
    Stack resumed;
    CHECK(resumed.load(deleted.save()) && resumed.save() == deleted.save());
    CHECK(resumed.memory().isEmpty() && resumed.unsavableLane() == 0);
    resumed.recall(resumed.presets[1].layout);
    CHECK(visible(resumed.layers[0], resumed.preview).isEmpty());
    CHECK(visible(resumed.layers[1], resumed.preview) == QStringList{three.id});
    resumed.layers[1].independent = true;
    resumed.recall(resumed.presets[2].layout);
    CHECK(resumed.memory().contains(a.id) && !resumed.memory().contains(b.id));
    CHECK(visible(resumed.layers[1], resumed.preview) == QStringList{three.id});
    resumed.layers[1].independent = false;
    resumed.recall(resumed.presets[2].layout);
    CHECK(visible(resumed.layers[1], resumed.preview).isEmpty());
    groups.preview.prepend({four.id, {}});
    auto mixed = groups;
    mixed.layers[0].independent = true;
    mixed.preview.insert(1, {three.id, {}});
    mixed.program.prepend({four.id, {}});
    mixed.presets.append({"Both", {{a.id, {one.id}}, {c.id, {four.id}}}});
    mixed.presets.append({"Absent", {{b.id, {}}}});
    const auto live = mixed.program;
    CHECK(mixed.moveTiles({three.id, two.id, one.id}, 2, 1).isEmpty());
    const auto &dest = mixed.layers.at(2);
    CHECK(visible(dest, mixed.preview) == QStringList({four.id, two.id, three.id}));
    CHECK(findCue(mixed.preview, two.id)->frame.left == 15);
    CHECK(mixed.program == live && mixed.matches(mixed.presets[1].layout, mixed.program));
    CHECK(mixed.presets[0].layout.value(c.id) == QStringList({two.id, three.id}));
    CHECK(!mixed.presets[2].layout.contains(c.id));
    mixed.erase(c.id);
    CHECK(mixed.layers.size() == 3);
    mixed.erase(a.id);
    mixed.take();
    Stack returned;
    CHECK(returned.load(mixed.save()) && returned.save() == mixed.save());
    CHECK(returned.memory().value(c.id) == QStringList({four.id, one.id}) && returned.unsavableLane() < 0);
    returned.layers.last().independent = true;
    returned.recall(returned.presets[0].layout);
    CHECK(returned.preview == live);
    returned.layers.last().independent = false;
    returned.recall(returned.presets[0].layout);
    auto multi = returned.memory();
    CHECK(returned.matches(multi, returned.preview));
    CHECK(returned.moveTiles({three.id}, 1, 0).isEmpty());
    CHECK(returned.preview.first().choice == three.id && returned.preview.last().choice == two.id);
    CHECK(returned.matches(multi, returned.preview));
    returned.choose(returned.layers.last(), {});
    returned.toggle(returned.layers.last(), {two.id});
    returned.toggle(returned.layers.last(), {three.id});
    CHECK(returned.matches(multi, returned.preview) && returned.preview.last().choice == two.id);
    returned.toggle(returned.layers.last(), {two.id});
    CHECK(!returned.matches(multi, returned.preview) && returned.preview.size() == 1);
    returned.recall(multi);
    CHECK(returned.preview.last().choice == two.id);
    CHECK(returned.removeTiles({three.id}).isEmpty());
    CHECK(returned.presets[0].layout[c.id] == QStringList{two.id});
    auto inactive = groups;
    CHECK(inactive.moveTiles({one.id}, 2, 1).isEmpty());
    CHECK(inactive.preview == groups.preview && inactive.presets[0].layout == groups.presets[0].layout);
    CHECK(inactive.moveTiles({two.id}, 1, 0).isEmpty());
    CHECK(inactive.presets.first().layout.value(b.id) == QStringList({three.id, two.id}));
    CHECK(inactive.preview.last().choice == two.id);
    auto held = groups;
    held.layers[2].independent = true;
    CHECK(held.moveTiles({two.id}, 2, 0).isEmpty());
    CHECK(held.presets[0].layout.contains(a.id) && held.presets[0].layout.value(a.id).isEmpty());
    CHECK(held.presets[0].layout.value(c.id) == QStringList{two.id} &&
          !held.included(held.presets[0].layout).contains(c.id));
    groups.preview.clear();
    groups.recall(groups.presets.first().layout);
    CHECK(groups.moveTiles({two.id}, 2, 1).isEmpty());
    CHECK(groups.preview.first().choice == two.id &&
          visible(groups.layers.first(), groups.preview).isEmpty());
    groups.preview.clear();
    groups.recall(groups.presets.first().layout);
    CHECK(groups.preview.first().frame.left == 15 && groups.preview.last().choice == three.id);
    CHECK(groups.program.last().choice == one.id && groups.layers.at(2).choices.last().source == one.source);
    CHECK(groups.moveTiles({one.id}, 0, 1).isEmpty());
    Stack afterMove;
    CHECK(afterMove.load(groups.save()) && afterMove.save() == groups.save());
    CHECK(afterMove.moveTiles({two.id, four.id}, 2, 0).isEmpty());
    CHECK(afterMove.layers.at(2).choices.last().id == two.id);
    groups.presets.clear();
    groups.preview.clear();
    CHECK(groups.moveTiles({three.id, two.id}, 0, 0).isEmpty());
    CHECK(groups.layers.first().choices.first().id == three.id &&
          groups.layers.first().choices.at(1).id == two.id);
    CHECK(groups.removeTiles({two.id, three.id}).isEmpty());
    CHECK(groups.layers.first().choices.size() == 1 && groups.layers.first().choices.first().id == one.id);
    Stack s;
    Layer title, video;
    CHECK(!title.independent && !video.independent);
    title.independent = video.independent = true;
    Stack legacy;
    CHECK(legacy.load(R"json({"version":2,"layers":[
        {"id":"50caa712-96a4-47ef-ac7c-7e15f8914579","name":"Camera","independent":false},
        {"id":"3ab63f82-d8a0-4ff2-ab79-03af54037117","name":"Logo","independent":true},
        {"id":"2dbd1c58-9030-49b1-af8b-718100851518","name":"Slides"}]})json"));
    CHECK(legacy.memory().isEmpty());
    for (auto &l : legacy.layers)
        l.choices.append(Choice{"Still", uid()});
    CHECK(legacy.memory().size() == 2 && legacy.memory().contains(legacy.layers.first().id) &&
          !legacy.memory().contains(legacy.layers.at(1).id));
    CHECK(legacy.thumbnailScale == 6 && !legacy.layers.first().collapsed);
    Stack migrated;
    CHECK(migrated.load(legacy.save()) && migrated.memory() == legacy.memory());
    CHECK(migrated.order() == legacy.order() && !legacy.save().contains("Camera"));
    Stack framing;
    CHECK(framing.load(R"json({"version":2,"layers":[{"id":"50caa712-96a4-47ef-ac7c-7e15f8914579",
        "choices":[{"id":"3ab63f82-d8a0-4ff2-ab79-03af54037117"}]}],"sceneA":"legacy","preview":{
        "50caa712-96a4-47ef-ac7c-7e15f8914579":["3ab63f82-d8a0-4ff2-ab79-03af54037117",true,75,25,25,50,true]}})json",
                       {1280, 720}));
    Frame square = framing.preview.first().frame;
    CHECK(framing.scenes[0].isEmpty() && square.x == 960 && square.y == 180 && square.width == 320 &&
          square.height == 360 && square.clip && square.bounds == 3);
    title.choices = {{"First"}, {"Second"}};
    video.choices = {{"Input", uid()}};
    s.layers = {title, video};
    s.preview = {{video.choices.first().id, {}}, {title.choices.first().id, {}}};
    CHECK(s.memory().isEmpty() && s.included({{video.id, QStringList{video.choices.first().id}}}).isEmpty());
    s.layers.last().independent = false;
    CHECK(s.memory().size() == 1 && s.memory().contains(video.id));
    s.take();
    CHECK(s.fresh);
    s.reset();
    s.presets.append(Preset{"Wide", s.memory()});
    s.preview.last().choice = title.choices.last().id;
    s.preview.first().frame = {75, 28, -.25f, .44f, 31, 5, 3, 0, 320, 320, true, 20, 15, 8, 23, 4, 3, 1};

    s.layers.swapItemsAt(0, 1);
    CHECK(s.programOrder != s.order());
    CHECK(!s.program.first().frame.clip);
    CHECK(s.program.last().choice == title.choices.first().id);
    s.layers.first().collapsed = true;
    s.thumbnailScale = Stack::maxScale;
    Stack copy;
    CHECK(copy.load(s.save()));
    CHECK(copy.save() == s.save());
    CHECK(copy.layers.first().choices.first().nativeAudio);
    Stack oldRouting;
    CHECK(oldRouting.load(s.save().replace("\"mediaAudio\":true", "\"mediaAudio\":false")));
    CHECK(!oldRouting.layers.first().choices.first().duplicate("Detail").nativeAudio);
    copy.recall(copy.presets.first().layout);
    CHECK(!(*findCue(copy.preview, video.choices.first().id)).frame.clip);
    copy.layers.first().choices.first().frame.left = 31;
    copy.recall(copy.presets.first().layout);
    CHECK((*findCue(copy.preview, video.choices.first().id)).frame.left == 31 &&
          !(*findCue(copy.program, video.choices.first().id)).frame.left);
    CHECK(copy.matches(copy.presets.first().layout, copy.preview));
    CHECK(copy.matches(copy.presets.first().layout, copy.program));
    auto v3 = QJsonDocument::fromJson(copy.save()).object();
    v3["version"] = 3;
    QJsonObject saved{{video.id, QJsonArray{video.choices.first().id, true, Frame{}.encode()}}};
    v3["program"] = saved;
    v3["preview"] = saved;
    auto v4 = v3;
    v4["version"] = 4;
    v4["presets"] = QJsonArray{QJsonObject{
        {"name", "Legacy"}, {"layout", QJsonObject{{video.id, video.choices.first().id}, {title.id, ""}}}}};
    Stack previous;
    CHECK(previous.load(QJsonDocument(v4).toJson()));
    CHECK(previous.matches(previous.presets.first().layout, previous.preview));
    CHECK(previous.presets.first().layout.contains(title.id) &&
          previous.presets.first().layout.value(title.id).isEmpty());
    auto cue = saved[video.id].toArray();
    auto frame = cue[2].toArray();
    frame[13] = 70;
    cue[2] = frame;
    saved[video.id] = cue;
    auto preset = QJsonObject{{"name", "Detail"}, {"layout", saved}};
    v3["presets"] = QJsonArray{preset, preset};
    Stack converted;
    CHECK(converted.load(QJsonDocument(v3).toJson()));
    CHECK(converted.layers.first().choices.size() == 2);
    CHECK(converted.presets[0].layout == converted.presets[1].layout);
    auto detail = converted.layers.first().choices.last();
    CHECK(detail.name == "Input (Detail)" && detail.frame.right == 70 &&
          detail.source == video.choices.first().source);
    CHECK(converted.presets.first().layout.value(video.id) == QStringList{detail.id});
    converted.recall(converted.presets.first().layout);
    CHECK(converted.preview.first().frame.right == 70 &&
          !(*findCue(converted.program, video.choices.first().id)).frame.right);
    Stack reloaded;
    CHECK(reloaded.load(converted.save()) && reloaded.save() == converted.save());
    auto graphic = title.choices.first();
    CHECK(graphic.duplicate("Variant").asset() == graphic.id);
    CHECK(copy.layers.first().collapsed && copy.thumbnailScale == Stack::maxScale);
    CHECK((*findCue(copy.preview, title.choices.last().id)).choice == title.choices.last().id);
    copy.reset();
    CHECK(copy.preview == s.program && copy.order() == s.programOrder);
    s.take();
    CHECK(s.fresh);
    s.reset();
    s.erase(video.id);
    CHECK(s.layers.size() == 2);
    s.choose(video, {});
    s.take();
    CHECK(s.fresh);
    s.reset();
    s.erase(video.id);
    CHECK(s.layers.size() == 1 && s.presets.first().layout.isEmpty());
    CHECK(!s.load("{\"version\":2}"));
}
