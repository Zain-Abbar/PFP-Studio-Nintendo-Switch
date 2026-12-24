// The small web server behind "Send from phone". It only runs while that screen is
// open, only answers the secret address in the QR code, and only accepts pictures.
#include "app.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PORT 8080
#define CONNS 6
#define HEAD_MAX 8192
#define BODY_MAX (24u * 1024 * 1024)
#define IDLE_MS 20000

typedef struct {
    int fd;
    uint64_t last;
    char head[HEAD_MAX + 1];
    size_t head_len, body_len, body_got, out_len, out_sent;
    uint8_t *body;
    char *out;
} Conn;

static int s_listen = -1;
static Conn s_conn[CONNS];
static char s_key[12], s_saved[256];
static int s_count;

static const char PAGE[] =
"<!DOCTYPE html><html dir=\"%s\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<meta name=\"referrer\" content=\"no-referrer\"><title>PFP Studio</title><style>"
"*{box-sizing:border-box}body{margin:0;min-height:100vh;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:20px;"
"padding:24px;background:#14181f;color:#f1f4f8;font:17px/1.5 system-ui,sans-serif;text-align:center}h1{font-size:26px;margin:0}"
"label{display:block;width:100%%;max-width:340px;padding:18px;border-radius:16px;background:#37d3b2;color:#08231d;font-weight:600;font-size:19px;cursor:pointer}"
"input{position:absolute;opacity:0;width:1px;height:1px}input:focus-visible+label{outline:3px solid #fff}"
"img{width:200px;height:200px;object-fit:cover;border-radius:50%%;display:none}p{margin:0;color:#9aa6b6;min-height:52px;max-width:340px}</style></head>"
"<body><h1>PFP Studio</h1><img id=\"i\" alt=\"\"><input id=\"f\" type=\"file\" accept=\"image/*\" multiple><label for=\"f\">%s</label><p id=\"s\" role=\"status\"></p><script>"
"const T=[\"%s\",\"%s\",\"%s\"],f=document.getElementById('f'),s=document.getElementById('s'),i=document.getElementById('i');"
"async function small(x){try{const b=await createImageBitmap(x,{imageOrientation:'from-image'}),k=Math.min(1,1600/Math.max(b.width,b.height)),c=document.createElement('canvas');"
"c.width=Math.max(1,Math.round(b.width*k));c.height=Math.max(1,Math.round(b.height*k));const g=c.getContext('2d');g.fillStyle='#fff';g.fillRect(0,0,c.width,c.height);"
"g.imageSmoothingQuality='high';g.drawImage(b,0,0,c.width,c.height);return await new Promise(r=>c.toBlob(r,'image/jpeg',.92))||x}catch(e){return x}}"
"f.onchange=async()=>{let ok=0,bad=0;const a=[...f.files];for(const x of a){s.textContent=T[0]+' '+(ok+bad+1)+'/'+a.length;"
"try{const b=await small(x),r=await fetch(location.pathname,{method:'POST',body:b});if(!r.ok)throw 0;ok++;i.src=URL.createObjectURL(b);i.style.display='block'}catch(e){bad++}}"
"s.textContent=bad?T[2]:T[1];f.value=''}</script></body></html>";

static void drop(Conn *c)
{
    if (c->fd >= 0) close(c->fd);
    free(c->body);
    free(c->out);
    memset(c, 0, sizeof *c);
    c->fd = -1;
}
static void reply(Conn *c, const char *status, const char *type, const char *body)
{
    size_t n = strlen(body), cap = n + 512;
    free(c->out);
    if (!(c->out = malloc(cap))) { drop(c); return; }
    c->out_len = snprintf(c->out, cap, "HTTP/1.1 %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %u\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n%s",
        status, type, (unsigned)n, body);
    c->out_sent = 0;
}
static void page(Conn *c)
{
    size_t cap = sizeof PAGE + 1024;
    char *b = malloc(cap);
    if (!b) { drop(c); return; }
    snprintf(b, cap, PAGE, g_rtl ? "rtl" : "ltr", tr("Choose pictures"), tr("Sending"),
             tr("Sent! Look at your Switch."), tr("Some pictures couldn't be sent. Please try again."));
    reply(c, "200 OK", "text/html", b);
    free(b);
}
static void store(Conn *c)
{
    const char *ext = image_type(c->body, c->body_len);
    if (!ext) { reply(c, "415 Unsupported Media Type", "text/plain", "Not a picture this app can read."); return; }
    char when[32] = "", path[256];
    struct stat st;
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (tm) strftime(when, sizeof when, " %Y-%m-%d %H.%M.%S", tm);
    snprintf(path, sizeof path, "%s" PICTURE_DIR "/Phone%s.%s", plat_root(), when, ext);
    for (int n = 2; n < 1000 && stat(path, &st) == 0; n++)
        snprintf(path, sizeof path, "%s" PICTURE_DIR "/Phone%s (%d).%s", plat_root(), when, n, ext);
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(c->body, 1, c->body_len, f) == c->body_len;
    if (f && fclose(f)) ok = false;
    if (f && !ok) remove(path);
    if (!ok) { reply(c, "507 Insufficient Storage", "text/plain", "Couldn't save the picture."); return; }
    snprintf(s_saved, sizeof s_saved, "%s", path);
    s_count++;
    reply(c, "200 OK", "text/plain", "OK");
}

static void parse_head(Conn *c)     // called once the blank line has arrived
{
    char method[8] = "", path[64] = "", want[16];
    char *end = strstr(c->head, "\r\n\r\n");
    size_t used = end + 4 - c->head, extra = c->head_len - used;
    snprintf(want, sizeof want, "/%s", s_key);
    if (sscanf(c->head, "%7s %63s", method, path) != 2 || strcmp(path, want)) {
        reply(c, "404 Not Found", "text/plain", "Scan the QR code on your Switch.");
        return;
    }
    if (!strcmp(method, "GET")) { page(c); return; }
    if (strcmp(method, "POST")) { reply(c, "405 Method Not Allowed", "text/plain", ""); return; }
    unsigned long len = 0;
    for (char *l = strstr(c->head, "\r\n"); l && l < end; l = strstr(l + 2, "\r\n"))
        if (!strncasecmp(l + 2, "Content-Length:", 15)) len = strtoul(l + 17, NULL, 10);
    if (!len || len > BODY_MAX) { reply(c, "413 Content Too Large", "text/plain", "Too large."); return; }
    if (!(c->body = malloc(len))) { reply(c, "503 Service Unavailable", "text/plain", "Out of memory."); return; }
    c->body_len = len;
    if (extra > len) extra = len;
    memcpy(c->body, c->head + used, extra);
    c->body_got = extra;
    if (c->body_got == c->body_len) store(c);
}

static void serve(Conn *c, uint64_t now)
{
    for (int budget = 32; budget > 0 && c->fd >= 0; budget--) {
        ssize_t n;
        if (c->out) {
            n = send(c->fd, c->out + c->out_sent, c->out_len - c->out_sent, MSG_NOSIGNAL);
            if (n > 0) { c->out_sent += n; c->last = now; }
            if (c->out_sent == c->out_len) { shutdown(c->fd, SHUT_WR); drop(c); return; }
        } else if (c->body) {
            n = recv(c->fd, c->body + c->body_got, c->body_len - c->body_got, 0);
            if (n > 0) { c->body_got += n; c->last = now; if (c->body_got == c->body_len) store(c); }
        } else {
            n = recv(c->fd, c->head + c->head_len, HEAD_MAX - c->head_len, 0);
            if (n > 0) {
                c->head_len += n;
                c->head[c->head_len] = 0;
                c->last = now;
                if (strstr(c->head, "\r\n\r\n")) parse_head(c);
                else if (c->head_len == HEAD_MAX) { drop(c); return; }
            }
        }
        if (n > 0) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        drop(c);       // closed or failed
        return;
    }
    if (c->fd >= 0 && now - c->last > IDLE_MS) drop(c);
}

bool net_open(char *url, size_t n)
{
    char ip[32];
    s_count = 0;
    s_saved[0] = 0;
    for (int i = 0; i < CONNS; i++) { memset(&s_conn[i], 0, sizeof s_conn[i]); s_conn[i].fd = -1; }
    if (!plat_net_start(ip, sizeof ip)) return false;
    s_listen = socket(AF_INET, SOCK_STREAM, 0);
    int on = 1;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (s_listen >= 0) setsockopt(s_listen, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (s_listen < 0 || bind(s_listen, (struct sockaddr *)&a, sizeof a) || listen(s_listen, CONNS)
        || fcntl(s_listen, F_SETFL, fcntl(s_listen, F_GETFL, 0) | O_NONBLOCK) < 0) { net_close(); return false; }
    uint8_t r[8];
    plat_random(r, sizeof r);
    for (int i = 0; i < 8; i++) s_key[i] = "abcdefghjkmnpqrstuvwxyz23456789"[r[i] % 31];
    s_key[8] = 0;
    snprintf(url, n, "http://%s:%d/%s", ip, PORT, s_key);
    return true;
}
void net_close(void)
{
    if (s_listen >= 0) close(s_listen);
    s_listen = -1;
    for (int i = 0; i < CONNS; i++) drop(&s_conn[i]);
    plat_net_stop();
}
int net_poll(char *newest, size_t n)
{
    uint64_t now = plat_ms();
    if (s_listen < 0) return s_count;
    for (int i = 0; i < CONNS; i++) {
        if (s_conn[i].fd < 0) {
            int fd = accept(s_listen, NULL, NULL);
            if (fd < 0) continue;
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            s_conn[i].fd = fd;
            s_conn[i].last = now;
        }
        serve(&s_conn[i], now);
    }
    snprintf(newest, n, "%s", s_saved);
    return s_count;
}
