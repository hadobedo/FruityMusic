#include <assert.h>
#include "../src/spk/mix.h"

int main(void) {
    static struct stream music = {.route = 3, .vol = 16384, .padvol = 8192};
    static struct stream app = {.route = 3, .vol = 32768, .padvol = -1};
    static int16_t pcm[4800*2] = {16000, -8000};
    int16_t buses[] = {30000, -30000, 400};
    struct mix m = {0};
    enqueue(&music, pcm, 4799, 0);
    assert(!mix_stream(&music, &m) && music.count == 4799);
    enqueue(&music, pcm, 1, 0);
    enqueue(&app, buses, 1, 1);
    assert(mix_stream(&music, &m) == 3 && mix_stream(&app, &m) == 3);
    assert(clip(m.tv[0]) == 32767 && clip(m.tv[1]) == -32768 && m.pad[0] == 1400);
    flush(&app);
    assert(music.count == 4800 - GRAIN);
    app.sync = -500;
    enqueue(&app, buses, 1, 1);
    for (int i = 0; i <= DCAP / GRAIN; i++) {
        m = (struct mix){0};
        mix_stream(&app, &m);
        for (int j = 0; j < GRAIN; j++)
            assert(m.pad[j] == (i * GRAIN + j == DCAP ? 400 : 0));
    }
    flush(&app);
    app.sync = 1;
    enqueue(&app, buses, 1, 1);
    m = (struct mix){0};
    mix_stream(&app, &m);
    assert(m.pad[0] == 400 && !m.tv[0] && m.tv[96] == 30000);
    app.route = SPK_PAD;
    enqueue(&app, buses, 1, 1);
    m = (struct mix){0};
    assert(mix_stream(&app, &m) == SPK_PAD && !m.tv[0] && !m.tv[96]);
}
