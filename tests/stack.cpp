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
    CHECK(grouped.completeGroups() && grouped.preview.size() == 2);
    grouped.recall(grouped.presets.front().layout);
    CHECK(grouped.matches(grouped.presets.front().layout, grouped.preview));
    CHECK(!grouped.matches(grouped.presets.front().layout, grouped.program));
    CHECK(grouped.moveTiles({pair.id}, 1, 1));
    CHECK(grouped.layers[0].groups.isEmpty() && grouped.layers[1].group(two.id)->id == pair.id);
    CHECK(grouped.program == groups.program && grouped.preview.size() == 3);
    CHECK(grouped.layers[0].color == "#116633" && grouped.layers[1].color.isEmpty());
    CHECK(grouped.moveTiles({two.id}, 1, 1, pair.id));
    CHECK(grouped.layers[1].groups.first().members == QStringList({two.id, one.id}));
    CHECK(grouped.removeTiles({one.id}) && grouped.layers[1].groups.isEmpty());
    CHECK(grouped.program == groups.program && grouped.preview.size() == 2);
    auto unchanged = groups.save();
    CHECK(!groups.moveTiles({one.id, uid()}, 2, 0));
    CHECK(!groups.moveTiles({one.id}, 2, 3));
    CHECK(!groups.removeTiles({three.id, uid()}));
    CHECK(groups.save() == unchanged);
    auto deleted = groups;
    deleted.program.prepend({three.id, two.frame});
    deleted.presets.append({"Only one", {{a.id, QStringList{one.id}}}});
    deleted.presets.append({"Both", {{a.id, QStringList{one.id}}, {b.id, QStringList{three.id}}}});
    CHECK(deleted.removeTiles({one.id, three.id}));
    CHECK(deleted.layers[0].choices.size() == 1 && deleted.layers[0].choices.first().source == one.source);
    CHECK(deleted.preview == groups.preview && findCue(deleted.program, three.id)->frame == two.frame);
    CHECK(deleted.presets[0].layout[a.id] == QStringList{two.id} &&
          deleted.presets[0].layout[b.id].isEmpty());
    CHECK(deleted.presets[1].layout == Layout({{a.id, QStringList{}}}));
    CHECK(!deleted.matches(deleted.presets[1].layout, deleted.program));
    deleted.take();
    Stack resumed;
    CHECK(resumed.load(deleted.save()) && resumed.save() == deleted.save());
    CHECK(resumed.memory().size() == 3 && resumed.preview.isEmpty());
    CHECK(resumed.layers[0].removed.isEmpty() && resumed.layers[1].removed.isEmpty());
    groups.preview.prepend({four.id, {}});
    auto mixed = groups;
    mixed.layers[0].independent = true;
    mixed.preview.insert(1, {three.id, {}});
    mixed.program.prepend({four.id, {}});
    mixed.presets.append({"Both", {{a.id, {one.id}}, {c.id, {four.id}}}});
    mixed.presets.append({"Absent", {{b.id, {}}}});
    const auto live = mixed.program;
    CHECK(mixed.moveTiles({three.id, two.id, one.id}, 2, 1));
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
    CHECK(returned.memory().value(c.id) == QStringList({four.id, one.id}));
    returned.layers.last().independent = true;
    returned.recall(returned.presets[0].layout);
    CHECK(returned.preview == live);
    returned.layers.last().independent = false;
    returned.recall(returned.presets[0].layout);
    auto multi = returned.memory();
    CHECK(returned.matches(multi, returned.preview));
    CHECK(returned.moveTiles({three.id}, 1, 0));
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
    CHECK(returned.removeTiles({three.id}));
    CHECK(returned.presets[0].layout[c.id] == QStringList{two.id});
    auto inactive = groups;
    CHECK(inactive.moveTiles({one.id}, 2, 1));
    CHECK(inactive.preview == groups.preview && inactive.presets[0].layout == groups.presets[0].layout);
    CHECK(inactive.moveTiles({two.id}, 1, 0));
    CHECK(inactive.presets.first().layout.value(b.id) == QStringList({three.id, two.id}));
    CHECK(inactive.preview.last().choice == two.id);
    auto held = groups;
    held.layers[2].independent = true;
    CHECK(held.moveTiles({two.id}, 2, 0));
    CHECK(held.presets[0].layout.contains(a.id) && held.presets[0].layout.value(a.id).isEmpty());
    CHECK(held.presets[0].layout.value(c.id) == QStringList{two.id} &&
          !held.included(held.presets[0].layout).contains(c.id));
    groups.preview.clear();
    groups.recall(groups.presets.first().layout);
    CHECK(groups.moveTiles({two.id}, 2, 1));
    CHECK(groups.preview.first().choice == two.id &&
          visible(groups.layers.first(), groups.preview).isEmpty());
    groups.preview.clear();
    groups.recall(groups.presets.first().layout);
    CHECK(groups.preview.first().frame.left == 15 && groups.preview.last().choice == three.id);
    CHECK(groups.program.last().choice == one.id && groups.layers.at(2).choices.last().source == one.source);
    CHECK(groups.moveTiles({one.id}, 0, 1));
    Stack afterMove;
    CHECK(afterMove.load(groups.save()) && afterMove.save() == groups.save());
    CHECK(afterMove.moveTiles({two.id, four.id}, 2, 0));
    CHECK(afterMove.layers.at(2).choices.last().id == two.id);
    groups.presets.clear();
    groups.preview.clear();
    CHECK(groups.moveTiles({three.id, two.id}, 0, 0));
    CHECK(groups.layers.first().choices.first().id == three.id &&
          groups.layers.first().choices.at(1).id == two.id);
    CHECK(groups.removeTiles({two.id, three.id}));
    CHECK(groups.layers.first().choices.size() == 1 && groups.layers.first().choices.first().id == one.id);
    Stack s;
    Layer title, video;
    CHECK(!title.independent && !video.independent);
    title.independent = video.independent = true;
    title.choices << one;
    s.layers = {title, video};
    s.choose(title, {one.id});
    auto selection = s.memory();
    CHECK(selection.size() == 2 && selection.contains(video.id) && selection.value(video.id).isEmpty());
    s.choose(title, {});
    s.recall(selection);
    CHECK(s.preview.isEmpty() && !s.matches(selection, s.preview));
    s.layers[0].independent = false;
    s.recall(selection);
    CHECK(s.preview.size() == 1 && s.matches(selection, s.preview));
    s.recall({{video.id, {}}});
    CHECK(s.preview.size() == 1);
    auto data = QJsonDocument::fromJson(s.save()).object();
    data["version"] = 4;
    CHECK(!s.load(QJsonDocument(data).toJson()));
    return 0;
}
