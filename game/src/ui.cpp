#include "ui.h"

#include <emscripten.h>

// clang-format off
EM_JS(void, page_fail, (const char* why), { Module.page.fail(UTF8ToString(why)); });
EM_JS(void, page_read, (float* to), { Module.page.read(HEAPF32.subarray(to >> 2, (to >> 2) + 8)); });
EM_JS(void, page_show, (const float* frame, int size, const float* labels, int count), {
  Module.page.show(HEAPF32.subarray(frame >> 2, (frame >> 2) + size), HEAPF32.subarray(labels >> 2, (labels >> 2) + count));
});
EM_JS(void, page_loading, (float part), { Module.page.loading(part); });
EM_JS(void, page_ready, (const uint8_t* relief, int size), { Module.page.ready(HEAPU8.slice(relief, relief + size * size * 4), size); });
EM_JS(void, page_message, (const char* json), { Module.page.message(JSON.parse(UTF8ToString(json))); });
EM_JS(void, page_voice, (int id, int only_some, const char* speech, int size), { Module.page.voice(id, only_some !== 0, HEAPU8.slice(speech, speech + size)); });
EM_JS(int, page_on_phone, (), { return Module.page.phone ? 1 : 0; });
EM_JS(void, page_wrist, (int texture), {
  GLctx.bindTexture(GLctx.TEXTURE_2D, GL.textures[texture]);
  GLctx.texImage2D(GLctx.TEXTURE_2D, 0, GLctx.RGBA, GLctx.RGBA, GLctx.UNSIGNED_BYTE, Module.page.wrist());
});
// clang-format on

namespace ui {

void fail(const char* why) { page_fail(why); }
void read(Input& input) { page_read(&input.right); }
void show(const Frame& frame, const Label* labels) {
    page_show(&frame.oxygen, sizeof frame / 4, &labels->kind, static_cast<int>(frame.labels) * static_cast<int>(sizeof(Label) / 4));
}
void loading(float part) { page_loading(part); }
void ready(const std::uint8_t* relief, int size) { page_ready(relief, size); }
void message(const char* json) { page_message(json); }
void voice(int id, bool only_some, const char* speech, int size) { page_voice(id, only_some, speech, size); }
void draw_wrist(unsigned texture) { page_wrist(static_cast<int>(texture)); }
bool on_phone() { return page_on_phone(); }

}  // namespace ui
