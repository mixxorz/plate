#include "stack.hpp"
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
    Stack s;
    Layer title{"Titles"}, video{"Video"};
    title.independent = true;
    title.choices = {{"First"}, {"Second"}};
    video.choices = {{"Input", uid()}};
    s.layers = {title, video};
    s.preview[title.id] = {title.choices.first().id, true};
    s.preview[video.id] = {video.choices.first().id, true};
    s.take();
    CHECK(s.fresh);
    s.reset();
    s.presets.append(Preset{"Wide", s.memory()});
    s.preview[title.id].choice = title.choices.last().id;
    s.preview[video.id].box = {75, 28, 25, 44};
    s.preview[video.id].fill = true;
    s.layers.swapItemsAt(0, 1);
    CHECK(s.programOrder != s.order());
    CHECK(!s.program[video.id].fill);
    CHECK(s.program[title.id].choice == title.choices.first().id);
    Stack copy;
    CHECK(copy.load(s.save()));
    CHECK(copy.save() == s.save());
    copy.recall(copy.presets.first().layout);
    CHECK(!copy.preview[video.id].fill);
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
