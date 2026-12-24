// Switch side: screen, controller and the account service.
#include "app.h"
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>
#include <sys/time.h>

static Result g_acc_rc;

const char *plat_root(void) { return "sdmc:"; }

int plat_fonts(const uint8_t **fonts, int max)
{
    static const PlSharedFontType order[] = {
        PlSharedFontType_Standard, PlSharedFontType_ChineseSimplified,
        PlSharedFontType_ExtChineseSimplified, PlSharedFontType_ChineseTraditional,
        PlSharedFontType_KO,
    };
    int n = 0;
    for (size_t i = 0; i < sizeof order / sizeof *order && n < max; i++) {
        PlFontData fd;
        if (R_SUCCEEDED(plGetSharedFontByType(&fd, order[i]))) fonts[n++] = fd.address;
    }
    return n;
}

static void fail(char *err, size_t len, const char *what, Result rc)
{
    snprintf(err, len, "%s (%04d-%04d)", tr(what), 2000 + R_MODULE(rc), R_DESCRIPTION(rc));
}

int plat_list_users(User *out, int max, char *err, size_t errlen)
{
    AccountUid ids[ACC_USER_LIST_SIZE];
    s32 total = 0;
    if (R_FAILED(g_acc_rc)) { fail(err, errlen, "Couldn't open the account service", g_acc_rc); return -1; }
    Result rc = accountListAllUsers(ids, ACC_USER_LIST_SIZE, &total);
    if (R_FAILED(rc)) { fail(err, errlen, "Couldn't list the users", rc); return -1; }
    int n = 0;
    for (s32 i = 0; i < total && n < max; i++) {
        AccountProfile p;
        AccountProfileBase base;
        if (R_FAILED(accountGetProfile(&p, ids[i]))) continue;
        if (R_SUCCEEDED(accountProfileGet(&p, NULL, &base))) {
            out[n].id[0] = ids[i].uid[0];
            out[n].id[1] = ids[i].uid[1];
            memcpy(out[n].name, base.nickname, 32);
            out[n].name[32] = 0;
            n++;
        }
        accountProfileClose(&p);
    }
    return n;
}

uint8_t *plat_get_icon(const User *u, size_t *len)
{
    AccountUid uid = {{ u->id[0], u->id[1] }};
    AccountProfile p;
    u32 size = 0, got = 0;
    uint8_t *buf = NULL;
    if (R_FAILED(accountGetProfile(&p, uid))) return NULL;
    if (R_SUCCEEDED(accountProfileGetImageSize(&p, &size)) && size && size <= 0x100000 && (buf = malloc(size))) {
        if (R_FAILED(accountProfileLoadImage(&p, buf, size, &got)) || !got || got > size) {
            free(buf);
            buf = NULL;
        }
    }
    accountProfileClose(&p);
    *len = got;
    return buf;
}

// libnx has no wrapper for the profile editor, so these two calls are made directly:
//   acc:su          command 205  GetProfileEditor(uid) -> IProfileEditor
//   IProfileEditor  command 101  StoreWithImage(ProfileBase, UserData, jpeg)
bool plat_set_icon(const User *u, const uint8_t *jpg, size_t len, char *err, size_t errlen)
{
    AccountUid uid = {{ u->id[0], u->id[1] }};
    AccountProfile p;
    AccountProfileBase base;
    AccountUserData data;

    // Read the current profile so the name and everything else stay the same.
    Result rc = accountGetProfile(&p, uid);
    if (R_FAILED(rc)) { fail(err, errlen, "Couldn't open the profile", rc); return false; }
    rc = accountProfileGet(&p, &data, &base);
    accountProfileClose(&p);
    if (R_FAILED(rc)) { fail(err, errlen, "Couldn't read the profile", rc); return false; }

    Service editor;
    rc = serviceDispatchIn(accountGetServiceSession(), 205, uid,
        .out_num_objects = 1,
        .out_objects = &editor,
    );
    if (R_FAILED(rc)) { fail(err, errlen, "Couldn't edit the profile", rc); return false; }

    rc = serviceDispatchIn(&editor, 101, base,
        .buffer_attrs = {
            SfBufferAttr_FixedSize | SfBufferAttr_HipcPointer | SfBufferAttr_In,
            SfBufferAttr_HipcMapAlias | SfBufferAttr_In,
        },
        .buffers = {
            { &data, sizeof data },
            { jpg, len },
        },
    );
    serviceClose(&editor);
    if (R_FAILED(rc)) { fail(err, errlen, "The console refused the picture", rc); return false; }
    return true;
}

bool plat_ask_text(const char *header, const char *initial, char *out, size_t n)
{
    SwkbdConfig kb;
    if (R_FAILED(swkbdCreate(&kb, 0))) return false;
    swkbdConfigMakePresetDefault(&kb);
    swkbdConfigSetHeaderText(&kb, header);
    swkbdConfigSetInitialText(&kb, initial);
    swkbdConfigSetStringLenMax(&kb, 32);
    out[0] = 0;
    Result rc = swkbdShow(&kb, out, n);
    swkbdClose(&kb);
    return R_SUCCEEDED(rc);
}

const char *plat_language(void)
{
    static char code[9];
    u64 v = 0;
    if (R_SUCCEEDED(setInitialize())) {
        if (R_SUCCEEDED(setGetSystemLanguage(&v))) memcpy(code, &v, 8);
        setExit();
    }
    return code;
}
uint64_t plat_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000; }
void plat_random(void *out, size_t n) { randomGet(out, n); }

// One background thread at a time, so that slow work never freezes the screen.
static Thread s_thread;
static bool s_thread_open;
static volatile bool s_thread_done;
static void (*s_thread_fn)(void);
static void thread_main(void *arg)
{
    s_thread_fn();
    __atomic_store_n(&s_thread_done, true, __ATOMIC_RELEASE);
}
bool plat_async_busy(void)
{
    if (!s_thread_open) return false;
    if (!__atomic_load_n(&s_thread_done, __ATOMIC_ACQUIRE)) return true;
    threadWaitForExit(&s_thread);
    threadClose(&s_thread);
    s_thread_open = false;
    return false;
}
bool plat_async(void (*fn)(void))
{
    if (plat_async_busy()) return false;
    s_thread_fn = fn;
    s_thread_done = false;
    // Prefer another core. If that isn't allowed, use the default one.
    if (R_FAILED(threadCreate(&s_thread, thread_main, NULL, NULL, 0x80000, 0x2D, 1))
        && R_FAILED(threadCreate(&s_thread, thread_main, NULL, NULL, 0x80000, 0x2D, -2))) return false;
    if (R_FAILED(threadStart(&s_thread))) { threadClose(&s_thread); return false; }
    s_thread_open = true;
    return true;
}

static bool s_net;
bool plat_net_start(char *ip, size_t n)
{
    if (R_FAILED(socketInitializeDefault())) return false;
    s_net = true;
    struct in_addr a = { .s_addr = (in_addr_t)gethostid() };
    if (!a.s_addr || a.s_addr == htonl(INADDR_LOOPBACK) || a.s_addr == INADDR_NONE) { plat_net_stop(); return false; }
    snprintf(ip, n, "%s", inet_ntoa(a));
    return true;
}
void plat_net_stop(void)
{
    if (s_net) socketExit();
    s_net = false;
}

// A small HTTPS GET through the console's own TLS service, which checks the certificate.
bool plat_https_get(const char *host, const char *path, char *out, size_t n)
{
    char ip[32], req[512];
    bool ok = false, ctx_open = false, conn_open = false, ssl = false;
    SslContext ctx;
    SslConnection conn;
    int fd = -1, own = -1;
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *ai = NULL;
    size_t got = 0;
    if (!plat_net_start(ip, sizeof ip)) return false;
    if (getaddrinfo(host, "443", &hints, &ai) || !ai) goto done;
    if ((fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol)) < 0) goto done;
    struct timeval tv = { .tv_sec = 15 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, ai->ai_addr, ai->ai_addrlen)) goto done;
    if (R_FAILED(sslInitialize(1))) goto done;
    ssl = true;
    if (R_FAILED(sslCreateContext(&ctx, SslVersion_Auto))) goto done;
    ctx_open = true;
    if (R_FAILED(sslContextCreateConnection(&ctx, &conn))) goto done;
    conn_open = true;
    own = socketSslConnectionSetSocketDescriptor(&conn, fd);
    if (own < 0 && errno != ENOENT) goto done;
    fd = -1;                             // the TLS service has it now
    if (R_FAILED(sslConnectionSetHostName(&conn, host, strlen(host)))) goto done;
    u32 a = 0, b = 0;
    if (R_FAILED(sslConnectionDoHandshake(&conn, &a, &b, NULL, 0))) goto done;
    // HTTP/1.0 keeps the reply in one piece.
    int len = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: PFP-Studio/" APP_VERSION_TEXT
                       "\r\nAccept: application/json\r\nConnection: close\r\n\r\n", path, host);
    for (int sent = 0; sent < len; sent += a)
        if (R_FAILED(sslConnectionWrite(&conn, req + sent, len - sent, &a)) || !a) goto done;
    while (got < n - 1 && R_SUCCEEDED(sslConnectionRead(&conn, out + got, n - 1 - got, &a)) && a) got += a;
    out[got] = 0;
    char *body = strstr(out, "\r\n\r\n");
    if (body && strstr(out, " 200 ") && strstr(out, " 200 ") < body) {
        memmove(out, body + 4, strlen(body + 4) + 1);
        ok = true;
    }
done:
    if (conn_open) sslConnectionClose(&conn);
    if (ctx_open) sslContextClose(&ctx);
    if (ssl) sslExit();
    if (own >= 0) close(own);
    if (fd >= 0) close(fd);
    if (ai) freeaddrinfo(ai);
    plat_net_stop();
    return ok;
}

static uint32_t map_buttons(u64 k)
{
    uint32_t b = 0;
    if (k & HidNpadButton_A) b |= BTN_A;
    if (k & HidNpadButton_B) b |= BTN_B;
    if (k & HidNpadButton_X) b |= BTN_X;
    if (k & HidNpadButton_Y) b |= BTN_Y;
    if (k & HidNpadButton_Plus) b |= BTN_PLUS;
    if (k & HidNpadButton_Minus) b |= BTN_MINUS;
    if (k & HidNpadButton_L) b |= BTN_L;
    if (k & HidNpadButton_R) b |= BTN_R;
    if (k & HidNpadButton_AnyUp) b |= BTN_UP;
    if (k & HidNpadButton_AnyDown) b |= BTN_DOWN;
    if (k & HidNpadButton_AnyLeft) b |= BTN_LEFT;
    if (k & HidNpadButton_AnyRight) b |= BTN_RIGHT;
    return b;
}

static float axis(s32 v)
{
    float f = v / (float)JOYSTICK_MAX;
    return f > -.18f && f < .18f ? 0 : f;
}

int main(int argc, char **argv)
{
    Framebuffer fb;
    PadState pad;
    bool pl = R_SUCCEEDED(plInitialize(PlServiceType_User));
    g_acc_rc = accountInitialize(AccountServiceType_Administrator);

    framebufferCreate(&fb, nwindowGetDefault(), SCREEN_W, SCREEN_H, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&fb);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad);
    hidInitializeTouchScreen();
    ui_init();

    uint32_t old = 0;
    int held_frames = 0;
    bool run = true;
    while (run && appletMainLoop()) {
        padUpdate(&pad);
        u64 raw = padGetButtons(&pad);
        uint32_t held = map_buttons(raw);
        Input in = { .down = held & ~old };
        held_frames = held && held == old ? held_frames + 1 : 0;
        in.repeat = in.down | (held_frames > 20 && held_frames % 5 == 0 ? held : 0);
        old = held;
        HidAnalogStickState l = padGetStickPos(&pad, 0), r = padGetStickPos(&pad, 1);
        in.lx = axis(l.x); in.ly = axis(l.y); in.ry = axis(r.y);
        in.zoom = !!(raw & HidNpadButton_ZR) - !!(raw & HidNpadButton_ZL);

        HidTouchScreenState ts = {0};
        if (hidGetTouchScreenStates(&ts, 1))
            for (in.touches = 0; in.touches < ts.count && in.touches < 2; in.touches++) {
                in.x[in.touches] = ts.touches[in.touches].x;
                in.y[in.touches] = ts.touches[in.touches].y;
            }

        bool redrawn = false;
        run = ui_frame(&in, &redrawn);

        // framebufferEnd waits for the display, which also paces this loop.
        u32 stride;
        uint8_t *dst = framebufferBegin(&fb, &stride);
        if (!dst) break;
        for (int y = 0; y < SCREEN_H; y++)
            memcpy(dst + (size_t)y * stride, g_canvas + (size_t)y * SCREEN_W, SCREEN_W * 4);
        framebufferEnd(&fb);
    }

    ui_exit();
    framebufferClose(&fb);
    accountExit();
    if (pl) plExit();
    return 0;
}
