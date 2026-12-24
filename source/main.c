// Switch side: screen, controller and the account service.
#include "app.h"
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    snprintf(err, len, "%s (error %04d-%04d)", what, 2000 + R_MODULE(rc), R_DESCRIPTION(rc));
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

bool plat_ask_name(const char *initial, char *out, size_t n)
{
    SwkbdConfig kb;
    if (R_FAILED(swkbdCreate(&kb, 0))) {          // no keyboard: use the suggested name
        snprintf(out, n, "%s", initial);
        return true;
    }
    swkbdConfigMakePresetDefault(&kb);
    swkbdConfigSetHeaderText(&kb, "Name this preset");
    swkbdConfigSetInitialText(&kb, initial);
    swkbdConfigSetStringLenMax(&kb, 32);
    out[0] = 0;
    Result rc = swkbdShow(&kb, out, n);
    swkbdClose(&kb);
    return R_SUCCEEDED(rc);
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
