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
    groups.program[a.id] = {one.id, true, {}};
    groups.preview[a.id] = {two.id, true, two.frame};
    groups.presets.append({"Split", {{a.id, two.id}, {b.id, three.id}, {c.id, QString{}}}});
    auto unchanged = groups.save();
    CHECK(!groups.moveTiles({one.id, uid()}, 2, 0).isEmpty());
    CHECK(!groups.moveTiles({one.id}, 2, 3).isEmpty());
    CHECK(!groups.removeTiles({three.id, uid()}).isEmpty());
    CHECK(groups.save() == unchanged);
    auto deleted = groups;
    deleted.program[b.id] = {three.id, true, two.frame};
    deleted.presets.append({"Only one", {{a.id, one.id}}});
    deleted.presets.append({"Both", {{a.id, one.id}, {b.id, three.id}}});
    CHECK(deleted.removeTiles({one.id, three.id}).isEmpty());
    CHECK(deleted.layers[0].choices.size() == 1 && deleted.layers[0].choices.first().source == one.source);
    CHECK(deleted.preview == groups.preview && deleted.program[slot(three.id)].frame == two.frame);
    CHECK(deleted.presets[0].layout[a.id] == two.id && deleted.presets[0].layout[b.id].isEmpty());
    CHECK(deleted.presets[1].layout == Layout({{a.id, QString{}}}));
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
    groups.preview[c.id] = {four.id, true, {}};
    auto mixed = groups;
    mixed.layers[0].independent = true;
    mixed.preview[b.id] = {three.id, true, {}};
    mixed.program[c.id] = {four.id, true, {}};
    mixed.presets.append({"Both", {{a.id, one.id}, {c.id, four.id}}});
    mixed.presets.append({"Absent", {{b.id, QString{}}}});
    CHECK(mixed.moveTiles({three.id, two.id, one.id}, 2, 1).isEmpty());
    const auto &dest = mixed.layers.at(2);
    CHECK(visible(dest, mixed.preview) == QStringList{two.id});
    CHECK(mixed.preview[c.id].frame.left == 15);
    CHECK(visible(dest, mixed.program).size() == 2 && visible(dest, mixed.program).contains(one.id));
    CHECK(!mixed.matches(mixed.presets.at(1).layout, mixed.program));
    CHECK(mixed.presets[0].layout.value(c.id) == two.id && mixed.presets[1].layout.value(c.id) == four.id);
    CHECK(!mixed.presets[2].layout.contains(c.id));
    mixed.erase(c.id);
    CHECK(mixed.layers.size() == 3);
    mixed.erase(a.id);
    mixed.take();
    Stack returned;
    CHECK(returned.load(mixed.save()) && returned.save() == mixed.save());
    CHECK(returned.memory().isEmpty() && returned.unsavableLane() == 1);
    returned.layers.last().independent = true;
    returned.recall(returned.presets[1].layout);
    CHECK(visible(returned.layers.last(), returned.preview).size() == 2);
    returned.layers.last().independent = false;
    returned.recall(returned.presets[1].layout);
    CHECK(returned.memory().value(c.id) == four.id);
    auto inactive = groups;
    CHECK(inactive.moveTiles({one.id}, 2, 1).isEmpty());
    CHECK(inactive.preview == groups.preview && inactive.presets[0].layout == groups.presets[0].layout);
    CHECK(inactive.moveTiles({two.id}, 1, 0).isEmpty());
    CHECK(inactive.presets.first().layout.value(b.id) == three.id);
    CHECK(inactive.preview[b.id].choice == two.id);
    auto held = groups;
    held.layers[2].independent = true;
    CHECK(held.moveTiles({two.id}, 2, 0).isEmpty());
    CHECK(held.presets[0].layout.contains(a.id) && held.presets[0].layout.value(a.id).isEmpty());
    CHECK(held.presets[0].layout.value(c.id) == two.id &&
          !held.included(held.presets[0].layout).contains(c.id));
    groups.preview.clear();
    groups.recall(groups.presets.first().layout);
    CHECK(groups.moveTiles({two.id}, 2, 1).isEmpty());
    CHECK(groups.preview.value(c.id).choice == two.id && !groups.preview.value(a.id).visible);
    groups.preview.clear();
    groups.recall(groups.presets.first().layout);
    CHECK(groups.preview[c.id].frame.left == 15 && groups.preview[b.id].choice == three.id);
    CHECK(groups.program[a.id].choice == one.id && groups.layers.at(2).choices.last().source == one.source);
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
    CHECK(framing.load(R"json({"version":2,"layers":[],"sceneA":"legacy","preview":{
        "camera":["shot",true,75,25,25,50,true]}})json",
                       {1280, 720}));
    Frame square = framing.preview.value("camera").frame;
    CHECK(framing.scenes[0].isEmpty() && square.x == 960 && square.y == 180 && square.width == 320 &&
          square.height == 360 && square.clip && square.bounds == 3);
    title.choices = {{"First"}, {"Second"}};
    video.choices = {{"Input", uid()}};
    s.layers = {title, video};
    s.preview[title.id] = {title.choices.first().id, true};
    s.preview[video.id] = {video.choices.first().id, true};
    CHECK(s.memory().isEmpty() && s.included({{video.id, video.choices.first().id}}).isEmpty());
    s.layers.last().independent = false;
    CHECK(s.memory().size() == 1 && s.memory().contains(video.id));
    s.take();
    CHECK(s.fresh);
    s.reset();
    s.presets.append(Preset{"Wide", s.memory()});
    s.preview[title.id].choice = title.choices.last().id;
    s.preview[video.id].frame = {75, 28, -.25f, .44f, 31, 5, 3, 0, 320, 320, true, 20, 15, 8, 23, 4, 3, 1};

    s.layers.swapItemsAt(0, 1);
    CHECK(s.programOrder != s.order());
    CHECK(!s.program[video.id].frame.clip);
    CHECK(s.program[title.id].choice == title.choices.first().id);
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
    CHECK(!copy.preview[video.id].frame.clip);
    copy.layers.first().choices.first().frame.left = 31;
    copy.recall(copy.presets.first().layout);
    CHECK(copy.preview[video.id].frame.left == 31 && !copy.program[video.id].frame.left);
    CHECK(copy.matches(copy.presets.first().layout, copy.preview));
    CHECK(copy.matches(copy.presets.first().layout, copy.program));
    auto v3 = QJsonDocument::fromJson(copy.save()).object();
    v3["version"] = 3;
    auto saved = v3["program"].toObject();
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
    CHECK(converted.presets.first().layout.value(video.id) == detail.id);
    converted.recall(converted.presets.first().layout);
    CHECK(converted.preview[video.id].frame.right == 70 && !converted.program[video.id].frame.right);
    Stack reloaded;
    CHECK(reloaded.load(converted.save()) && reloaded.save() == converted.save());
    auto graphic = title.choices.first();
    CHECK(graphic.duplicate("Variant").asset() == graphic.id);
    CHECK(copy.layers.first().collapsed && copy.thumbnailScale == Stack::maxScale);
    CHECK(copy.preview[title.id].choice == title.choices.last().id);
    copy.reset();
    CHECK(copy.preview == s.program && copy.order() == s.programOrder);
    s.take();
    CHECK(s.fresh);
    s.reset();
    s.erase(video.id);
    CHECK(s.layers.size() == 2);
    s.preview[video.id].visible = false;
    s.take();
    CHECK(s.fresh);
    s.reset();
    s.erase(video.id);
    CHECK(s.layers.size() == 1 && s.presets.first().layout.isEmpty());
    CHECK(!s.load("{\"version\":2}"));
}
