#define _GNU_SOURCE
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef void CURL;
typedef int CURLcode;
struct curl_slist { char *data; struct curl_slist *next; };

#define CURLOPTTYPE_LONG 0
#define CURLOPTTYPE_OBJECTPOINT 10000
#define CURLOPTTYPE_FUNCTIONPOINT 20000
#define CURLOPT_URL (CURLOPTTYPE_OBJECTPOINT + 2)
#define CURLOPT_USERAGENT (CURLOPTTYPE_OBJECTPOINT + 18)
#define CURLOPT_POSTFIELDS (CURLOPTTYPE_OBJECTPOINT + 15)
#define CURLOPT_POSTFIELDSIZE (CURLOPTTYPE_LONG + 60)
#define CURLOPT_HTTPHEADER (CURLOPTTYPE_OBJECTPOINT + 23)
#define CURLOPT_POST (CURLOPTTYPE_LONG + 47)
#define CURLOPT_TIMEOUT (CURLOPTTYPE_LONG + 13)
#define CURLOPT_CONNECTTIMEOUT (CURLOPTTYPE_LONG + 78)
#define CURLOPT_SSL_VERIFYPEER (CURLOPTTYPE_LONG + 64)
#define CURLOPT_SSL_VERIFYHOST (CURLOPTTYPE_LONG + 81)
#define CURLOPT_FOLLOWLOCATION (CURLOPTTYPE_LONG + 52)
#define CURLOPT_ERRORBUFFER (CURLOPTTYPE_OBJECTPOINT + 10)
#define CURLOPT_WRITEFUNCTION (CURLOPTTYPE_FUNCTIONPOINT + 11)
#define CURLOPT_WRITEDATA (CURLOPTTYPE_OBJECTPOINT + 1)
#define CURLOPT_NOSIGNAL (CURLOPTTYPE_LONG + 99)
#define CURLE_OK 0

typedef CURL *(*curl_easy_init_t)(void);
typedef CURLcode (*curl_easy_setopt_t)(CURL *, int, ...);
typedef CURLcode (*curl_easy_perform_t)(CURL *);
typedef void (*curl_easy_cleanup_t)(CURL *);
typedef const char *(*curl_easy_strerror_t)(CURLcode);
typedef struct curl_slist *(*curl_slist_append_t)(struct curl_slist *, const char *);
typedef void (*curl_slist_free_all_t)(struct curl_slist *);
typedef CURLcode (*curl_global_init_t)(long);
typedef CURLcode (*curl_easy_getinfo_t)(CURL *, int, ...);
#define CURLINFO_LONG 0x200000
#define CURLINFO_RESPONSE_CODE (CURLINFO_LONG + 2)

static void die(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); exit(1);
}

static char *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    char *buf = (char*)malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return NULL; }
    fclose(f);
    buf[n] = 0;
    if (out_len) *out_len = (size_t)n;
    return buf;
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) e--;
    *e = 0;
    return s;
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s); char *p = (char*)malloc(n+1); if(!p) die("oom"); memcpy(p,s,n+1); return p;
}

static const char *guess_mime(const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext) return "image/jpeg";
    ext++;
    if (!strcasecmp(ext, "png")) return "image/png";
    if (!strcasecmp(ext, "jpg") || !strcasecmp(ext, "jpeg")) return "image/jpeg";
    if (!strcasecmp(ext, "webp")) return "image/webp";
    if (!strcasecmp(ext, "gif")) return "image/gif";
    if (!strcasecmp(ext, "bmp")) return "image/bmp";
    return "image/jpeg";
}

static char *b64_encode(const unsigned char *in, size_t len) {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t out_len = 4 * ((len + 2) / 3);
    char *out = (char*)malloc(out_len + 1);
    if (!out) die("oom");
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        unsigned int v = in[i] << 16;
        v |= (i + 1 < len ? in[i+1] : 0) << 8;
        v |= (i + 2 < len ? in[i+2] : 0);
        out[o++] = t[(v >> 18) & 63];
        out[o++] = t[(v >> 12) & 63];
        out[o++] = (i + 1 < len) ? t[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < len) ? t[v & 63] : '=';
    }
    out[o] = 0;
    return out;
}

typedef struct { char *data; size_t len; size_t cap; } buf_t;
static void buf_append(buf_t *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 4096;
        while (nc < b->len + n + 1) nc *= 2;
        char *p = (char*)realloc(b->data, nc);
        if (!p) die("oom");
        b->data = p; b->cap = nc;
    }
    memcpy(b->data + b->len, s, n); b->len += n; b->data[b->len] = 0;
}
static void buf_appends(buf_t *b, const char *s) { buf_append(b, s, strlen(s)); }
static void buf_appendc(buf_t *b, char c) { buf_append(b, &c, 1); }

static void json_escape_append(buf_t *b, const char *s) {
    buf_appendc(b, '"');
    for (const unsigned char *p = (const unsigned char*)s; *p; p++) {
        if (*p == '"' || *p == '\\') { buf_appendc(b, '\\'); buf_appendc(b, (char)*p); }
        else if (*p == '\n') buf_appends(b, "\\n");
        else if (*p == '\r') buf_appends(b, "\\r");
        else if (*p == '\t') buf_appends(b, "\\t");
        else if (*p < 0x20) { char tmp[8]; snprintf(tmp,sizeof(tmp),"\\u%04x",*p); buf_appends(b,tmp); }
        else buf_appendc(b, (char)*p);
    }
    buf_appendc(b, '"');
}

static size_t write_cb(void *ptr, size_t size, size_t nmemb, void *userdata) {
    size_t n = size * nmemb;
    buf_t *b = (buf_t*)userdata;
    buf_append(b, (const char*)ptr, n);
    return n;
}

/* minimal JSON string extractor: find "key" and return decoded value (malloc'd) */
static char *json_get_string(const char *json, const char *key) {
    char pat[256];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != ':') return NULL;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '"') return NULL;
    p++;
    buf_t out = {0};
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            if (*p == 'n') buf_appendc(&out, '\n');
            else if (*p == 'r') buf_appendc(&out, '\r');
            else if (*p == 't') buf_appendc(&out, '\t');
            else if (*p == '"' || *p == '\\' || *p == '/') buf_appendc(&out, *p);
            else if (*p == 'u') {
                unsigned int cp = 0; int ok = 1;
                for (int i=0;i<4;i++){ char h=p[1+i]; if(!h){ok=0;break;} cp<<=4;
                    if(h>='0'&&h<='9') cp|=h-'0'; else if(h>='a'&&h<='f') cp|=h-'a'+10; else if(h>='A'&&h<='F') cp|=h-'A'+10; else {ok=0;break;} }
                if (ok) {
                    if (cp < 0x80) buf_appendc(&out,(char)cp);
                    else if (cp < 0x800) { char s[2]={(char)(0xC0|(cp>>6)),(char)(0x80|(cp&0x3F))}; buf_append(&out,s,2); }
                    else { char s[3]={(char)(0xE0|(cp>>12)),(char)(0x80|((cp>>6)&0x3F)),(char)(0x80|(cp&0x3F))}; buf_append(&out,s,3); }
                    p += 4;
                } else buf_appendc(&out, 'u');
            } else buf_appendc(&out, *p);
            if (*p) p++;
        } else {
            buf_appendc(&out, *p++);
        }
    }
    if (!out.data) return xstrdup("");
    return out.data;
}

static char *parse_json_string(const char **pp) {
    const char *p = *pp;
    if (*p != '"') return NULL;
    p++;
    buf_t out = {0};
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            if (*p == 'n') buf_appendc(&out, '\n');
            else if (*p == 'r') buf_appendc(&out, '\r');
            else if (*p == 't') buf_appendc(&out, '\t');
            else if (*p == '"' || *p == '\\' || *p == '/') buf_appendc(&out, *p);
            else if (*p == 'u') {
                unsigned int cp = 0; int ok = 1;
                for (int i=0;i<4;i++){ char h=p[1+i]; if(!h){ok=0;break;} cp<<=4;
                    if(h>='0'&&h<='9') cp|=h-'0'; else if(h>='a'&&h<='f') cp|=h-'a'+10; else if(h>='A'&&h<='F') cp|=h-'A'+10; else {ok=0;break;} }
                if (ok) {
                    if (cp < 0x80) buf_appendc(&out,(char)cp);
                    else if (cp < 0x800) { char s[2]={(char)(0xC0|(cp>>6)),(char)(0x80|(cp&0x3F))}; buf_append(&out,s,2); }
                    else { char s[3]={(char)(0xE0|(cp>>12)),(char)(0x80|((cp>>6)&0x3F)),(char)(0x80|(cp&0x3F))}; buf_append(&out,s,3); }
                    p += 4;
                } else buf_appendc(&out, 'u');
            } else buf_appendc(&out, *p);
            if (*p) p++;
        } else {
            buf_appendc(&out, *p++);
        }
    }
    if (*p == '"') p++;
    *pp = p;
    if (!out.data) return xstrdup("");
    return out.data;
}

/* extract choices[0].message.content which may be string or array of {type:"text",text:"..."} */
static char *extract_content(const char *json) {
    const char *choices = strstr(json, "\"choices\"");
    if (!choices) return NULL;
    const char *msg = strstr(choices, "\"message\"");
    if (!msg) msg = choices; /* fallback */
    const char *content = strstr(msg, "\"content\"");
    if (!content) return NULL;
    const char *p = content + strlen("\"content\"");
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != ':') return NULL;
    p++;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '"') {
        return parse_json_string(&p);
    }
    if (*p == '[') {
        /* array of parts */
        buf_t out = {0};
        p++;
        while (*p && *p != ']') {
            /* find "text" fields inside objects */
            const char *next_obj = strchr(p, '{');
            const char *arr_end = strchr(p, ']');
            if (!next_obj || (arr_end && arr_end < next_obj)) break;
            p = next_obj;
            /* scan within this object for "text":"..." */
            int depth = 0;
            const char *obj_start = p;
            const char *obj_end = p;
            while (*obj_end) {
                if (*obj_end == '{') depth++;
                else if (*obj_end == '}') { depth--; if (depth == 0) { obj_end++; break; } }
                else if (*obj_end == '"') { /* skip string */
                    obj_end++;
                    while (*obj_end && *obj_end != '"') { if (*obj_end == '\\' && obj_end[1]) obj_end+=2; else obj_end++; }
                    if (*obj_end == '"') obj_end++;
                    continue;
                }
                obj_end++;
            }
            /* look for "text" key in [obj_start,obj_end) */
            const char *q = obj_start;
            while (q < obj_end) {
                const char *tk = strstr(q, "\"text\"");
                if (!tk || tk >= obj_end) break;
                const char *r = tk + 6;
                while (r < obj_end && isspace((unsigned char)*r)) r++;
                if (r < obj_end && *r == ':') {
                    r++; while (r < obj_end && isspace((unsigned char)*r)) r++;
                    if (r < obj_end && *r == '"') {
                        char *val = parse_json_string(&r);
                        if (val) {
                            if (out.len > 0) buf_appendc(&out, '\n');
                            buf_appends(&out, val);
                            free(val);
                        }
                    }
                }
                q = tk + 6;
            }
            p = obj_end;
        }
        if (out.data) return out.data;
        return NULL;
    }
    return NULL;
}

typedef struct {
    char *endpoint;
    char *api_key;
    char *model;
    char *key_file;
    char *config;
    char *image;
    char *prompt;
} opts_t;

static void setif(char **dst, const char *v) { if (v && *v) { free(*dst); *dst = xstrdup(v); } }

static void load_config_file(const char *path, opts_t *o) {
    size_t n=0; char *data = read_file(path, &n);
    if (!data) return;
    char *save=NULL; char *line = strtok_r(data, "\n", &save);
    while (line) {
        char *l = trim(line);
        if (*l && *l != '#') {
            char *eq = strchr(l, '=');
            if (eq) {
                *eq = 0;
                char *k = trim(l); char *v = trim(eq+1);
                /* strip optional quotes */
                size_t vl = strlen(v);
                if (vl >= 2 && ((v[0]=='"' && v[vl-1]=='"') || (v[0]=='\'' && v[vl-1]=='\''))) { v[vl-1]=0; v++; }
                if (!strcasecmp(k,"endpoint") || !strcasecmp(k,"api_endpoint") || !strcasecmp(k,"base_url")) { if(!o->endpoint) o->endpoint=xstrdup(v); }
                else if (!strcasecmp(k,"api_key") || !strcasecmp(k,"key")) { if(!o->api_key) o->api_key=xstrdup(v); }
                else if (!strcasecmp(k,"model")) { if(!o->model) o->model=xstrdup(v); }
                else if (!strcasecmp(k,"key_file")) { if(!o->key_file) o->key_file=xstrdup(v); }
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(data);
}

static void usage(void) {
    fprintf(stderr,
        "Usage: readimg [options] <image> [prompt]\n"
        "Options:\n"
        "  -c, --config FILE     Config file (key=value: endpoint, api_key, key_file, model)\n"
        "  -e, --endpoint URL    API endpoint (default: https://openrouter.ai/api/v1/chat/completions)\n"
        "  -k, --key KEY         API key (or set VISION_API_KEY / OPENROUTER_API_KEY)\n"
        "  -K, --key-file FILE   File containing API key\n"
        "  -m, --model MODEL     Model name (default: nvidia/nemotron-3.5-super-vl:free)\n"
        "  -p, --prompt TEXT     Prompt text\n"
        "  -h, --help            Show this help\n"
        "Env: VISION_ENDPOINT, VISION_API_KEY, OPENROUTER_API_KEY, VISION_MODEL, VISION_KEY_FILE, VISION_CONFIG\n");
}

int main(int argc, char **argv) {
    opts_t o; memset(&o,0,sizeof(o));
    const char *env;
    env = getenv("VISION_CONFIG"); if (env && *env) o.config = xstrdup(env);
    /* parse args */
    int i = 1;
    while (i < argc) {
        char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else if ((!strcmp(a,"-c")||!strcmp(a,"--config")) && i+1<argc) { setif(&o.config, argv[++i]); }
        else if ((!strcmp(a,"-e")||!strcmp(a,"--endpoint")) && i+1<argc) { setif(&o.endpoint, argv[++i]); }
        else if ((!strcmp(a,"-k")||!strcmp(a,"--key")) && i+1<argc) { setif(&o.api_key, argv[++i]); }
        else if ((!strcmp(a,"-K")||!strcmp(a,"--key-file")) && i+1<argc) { setif(&o.key_file, argv[++i]); }
        else if ((!strcmp(a,"-m")||!strcmp(a,"--model")) && i+1<argc) { setif(&o.model, argv[++i]); }
        else if ((!strcmp(a,"-p")||!strcmp(a,"--prompt")) && i+1<argc) { setif(&o.prompt, argv[++i]); }
        else if (a[0] == '-' && a[1]) { fprintf(stderr, "Unknown option: %s\n", a); usage(); return 2; }
        else {
            if (!o.image) o.image = xstrdup(a);
            else if (!o.prompt) o.prompt = xstrdup(a);
            else die("Too many arguments");
        }
        i++;
    }

    /* env (overrides config, but not explicit CLI) */
    if (!o.endpoint) { env=getenv("VISION_ENDPOINT"); if(env&&*env) o.endpoint=xstrdup(env); }
    if (!o.api_key) { env=getenv("VISION_API_KEY"); if(env&&*env) o.api_key=xstrdup(env); }
    if (!o.api_key) { env=getenv("OPENROUTER_API_KEY"); if(env&&*env) o.api_key=xstrdup(env); }
    if (!o.model) { env=getenv("VISION_MODEL"); if(env&&*env) o.model=xstrdup(env); }
    if (!o.key_file) { env=getenv("VISION_KEY_FILE"); if(env&&*env) o.key_file=xstrdup(env); }

    /* config file: explicit > env > default locations (fills only missing fields) */
    char cfgbuf[1024]; const char *cfg = o.config;
    if (!cfg) {
        const char *home = getenv("HOME"); if(!home) home="/root";
        snprintf(cfgbuf,sizeof(cfgbuf),"%s/.config/vision/config",home);
        if (access(cfgbuf, R_OK)==0) cfg = cfgbuf;
    }
    if (!cfg) {
        if (access("/root/opencode/vision/config", R_OK)==0) cfg = "/root/opencode/vision/config";
    }
    if (!cfg) {
        if (access("/root/opencode/vision/config.env", R_OK)==0) cfg = "/root/opencode/vision/config.env";
    }
    if (cfg) load_config_file(cfg, &o);

    if (!o.endpoint) o.endpoint = xstrdup("https://openrouter.ai/api/v1/chat/completions");
    if (!o.model) o.model = xstrdup("nvidia/nemotron-3.5-super-vl:free");
    if (!o.prompt) o.prompt = xstrdup("Describe this image in detail. If there is text, transcribe it.");
    if (!o.key_file) {
        /* default key file locations */
        if (access("/root/opencode/vision/openrouter.key", R_OK)==0) o.key_file=xstrdup("/root/opencode/vision/openrouter.key");
    }

    if (!o.image) { usage(); return 2; }

    /* load key */
    if (!o.api_key && o.key_file) {
        size_t kn=0; char *kd = read_file(o.key_file, &kn);
        if (kd) { char *t=trim(kd); o.api_key = xstrdup(t); free(kd); }
    }
    if (!o.api_key || !*o.api_key) die("ERROR: missing API key. Use -k, VISION_API_KEY/OPENROUTER_API_KEY, key_file, or config api_key.");

    /* read image */
    size_t img_len=0;
    unsigned char *img = (unsigned char*)read_file(o.image, &img_len);
    if (!img) die("ERROR: cannot read image: %s", o.image);
    char *b64 = b64_encode(img, img_len);
    free(img);
    const char *mime = guess_mime(o.image);

    /* build JSON payload */
    buf_t body = {0};
    buf_appends(&body, "{\"model\":");
    json_escape_append(&body, o.model);
    buf_appends(&body, ",\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":");
    json_escape_append(&body, o.prompt);
    buf_appends(&body, "},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:");
    buf_appends(&body, mime);
    buf_appends(&body, ";base64,");
    buf_appends(&body, b64);
    buf_appends(&body, "\"}}]}]}");
    free(b64);

    /* load libcurl */
    void *lh = dlopen("libcurl.so.4", RTLD_NOW);
    if (!lh) lh = dlopen("libcurl-gnutls.so.4", RTLD_NOW);
    if (!lh) die("ERROR: cannot load libcurl.so.4: %s", dlerror());
    curl_global_init_t cg = (curl_global_init_t)dlsym(lh, "curl_global_init");
    curl_easy_init_t ei = (curl_easy_init_t)dlsym(lh, "curl_easy_init");
    curl_easy_setopt_t es = (curl_easy_setopt_t)dlsym(lh, "curl_easy_setopt");
    curl_easy_perform_t ep = (curl_easy_perform_t)dlsym(lh, "curl_easy_perform");
    curl_easy_cleanup_t ec = (curl_easy_cleanup_t)dlsym(lh, "curl_easy_cleanup");
    curl_easy_strerror_t estr = (curl_easy_strerror_t)dlsym(lh, "curl_easy_strerror");
    curl_slist_append_t sa = (curl_slist_append_t)dlsym(lh, "curl_slist_append");
    curl_slist_free_all_t sf = (curl_slist_free_all_t)dlsym(lh, "curl_slist_free_all");
    curl_easy_getinfo_t gi = (curl_easy_getinfo_t)dlsym(lh, "curl_easy_getinfo");
    if (!ei||!es||!ep||!ec||!estr||!sa||!sf) die("ERROR: libcurl symbols missing");
    if (cg) cg(0);

    CURL *c = ei();
    if (!c) die("ERROR: curl_easy_init failed");
    buf_t resp = {0};
    char errbuf[256]; errbuf[0]=0;

    struct curl_slist *hdrs = NULL;
    char auth[4096];
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", o.api_key);
    hdrs = sa(hdrs, auth);
    hdrs = sa(hdrs, "Content-Type: application/json");
    hdrs = sa(hdrs, "HTTP-Referer: https://localhost");
    hdrs = sa(hdrs, "X-Title: opencode-stb-vision-helper");

    es(c, CURLOPT_URL, o.endpoint);
    es(c, CURLOPT_HTTPHEADER, hdrs);
    es(c, CURLOPT_POST, 1L);
    es(c, CURLOPT_POSTFIELDS, body.data);
    es(c, CURLOPT_POSTFIELDSIZE, (long)body.len);
    es(c, CURLOPT_WRITEFUNCTION, write_cb);
    es(c, CURLOPT_WRITEDATA, &resp);
    es(c, CURLOPT_TIMEOUT, 120L);
    es(c, CURLOPT_CONNECTTIMEOUT, 20L);
    es(c, CURLOPT_FOLLOWLOCATION, 1L);
    es(c, CURLOPT_NOSIGNAL, 1L);
    es(c, CURLOPT_ERRORBUFFER, errbuf);
    es(c, CURLOPT_USERAGENT, "readimg/1.0");

    CURLcode rc = ep(c);
    long http_code = 0;
    if (gi) gi(c, CURLINFO_RESPONSE_CODE, &http_code);
    sf(hdrs);
    ec(c);
    free(body.data);

    if (rc != CURLE_OK) {
        die("ERROR: curl: %s%s%s", estr(rc), errbuf[0]?" : ":"", errbuf[0]?errbuf:"");
    }
    if (!resp.data) die("ERROR: empty response");

    char *content = extract_content(resp.data);
    if (content && http_code >= 200 && http_code < 300) {
        printf("%s\n", content);
        free(content);
        free(resp.data);
        return 0;
    }
    if (content) free(content);

    /* error json or non-2xx */
    char *emsg = json_get_string(resp.data, "message");
    if (emsg && strstr(resp.data, "\"error\"")) {
        fprintf(stderr, "ERROR: API (HTTP %ld): %s\n", http_code, emsg);
        free(emsg);
        fprintf(stderr, "%s\n", resp.data);
        free(resp.data);
        return 1;
    }
    if (http_code < 200 || http_code >= 300) {
        fprintf(stderr, "ERROR: HTTP %ld\n%s\n", http_code, resp.data);
        free(resp.data);
        return 1;
    }
    /* fallback: print raw */
    printf("%s\n", resp.data);
    free(resp.data);
    return 0;
}
