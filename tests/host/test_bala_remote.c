/*
 * apps/user/bala/bala_remote.c as shipped, on a fake clock and fake ops: the state
 * machine (off, waiting, listening, driving), the URLs, the four handlers, the status
 * JSON, the row text and the guarantee that every way out of a session posts one zero.
 */
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "bala_cmd.h"
#include "bala_log.h"
#include "bala_remote.h"
#include "cJSON.h"
#include "tassert.h"

typedef struct {
    uint32_t now;
    int      listen_rc;
    int      listens, unlistens;
    bala_net_addr_t addrs[6];
    int      naddrs;
    int      entropy_rc;
    int      addr_calls;
    int      posts;
    float    last_speed, last_turn;
    int      zero_posts;
    int      tricks;
    bala_trick_id_t last_trick;
    char     logs[8][96];
    int      nlogs;
    char     outs[8][96];
    int      nouts;
} fake_t;

static uint32_t f_now(void *c) { return ((fake_t *)c)->now; }

static int f_listen(void *c, uint16_t port)
{
    (void)port;
    fake_t *f = c;
    f->listens++;
    return f->listen_rc;
}

static void f_unlisten(void *c) { ((fake_t *)c)->unlistens++; }

static int f_addrs(void *c, bala_net_addr_t *out, int max)
{
    fake_t *f = c;
    f->addr_calls++;
    int n = f->naddrs < max ? f->naddrs : max;
    memcpy(out, f->addrs, (size_t)n * sizeof(out[0]));
    return n;
}

static int f_entropy(void *c, uint8_t *buf, size_t n)
{
    fake_t *f = c;
    if (f->entropy_rc != 0) return f->entropy_rc;
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)(i * 3 + 1);
    return 0;
}

static void f_post(void *c, float s, float t)
{
    fake_t *f = c;
    f->posts++;
    f->last_speed = s;
    f->last_turn = t;
    if (s == 0.0f && t == 0.0f) f->zero_posts++;
}

static void f_trick(void *c, bala_trick_id_t id)
{
    fake_t *f = c;
    f->tricks++;
    f->last_trick = id;
}

static void f_log(void *c, const char *line)
{
    fake_t *f = c;
    if (f->nlogs < 8) snprintf(f->logs[f->nlogs++], sizeof(f->logs[0]), "%s", line);
}

static void f_out(void *c, const char *line)
{
    fake_t *f = c;
    if (f->nouts < 8) snprintf(f->outs[f->nouts++], sizeof(f->outs[0]), "%s", line);
}

static const bala_remote_ops_t k_ops = {
    .now_ms = f_now, .listen = f_listen, .unlisten = f_unlisten, .addrs = f_addrs,
    .entropy = f_entropy, .post = f_post, .trick = f_trick, .log = f_log, .out = f_out,
};

static fake_t F;
static bala_remote_t R;
static bala_remote_ops_t ops;

static void fresh(void)
{
    memset(&F, 0, sizeof(F));
    ops = k_ops;
    ops.ctx = &F;
    bala_remote_init(&R, &ops, 8080);
}

static void add_addr(const char *name, uint32_t a)
{
    (void)name;
    F.addrs[F.naddrs].addr = a;
    F.naddrs++;
}

#define IP(a, b, c, d) (((uint32_t)(a) << 24) | ((b) << 16) | ((c) << 8) | (d))

static bool logged(const char *needle)
{
    for (int i = 0; i < F.nlogs; i++)
        if (strstr(F.logs[i], needle)) return true;
    return false;
}

static void test_urls(void)
{
    bala_net_addr_t a[4];
    memset(a, 0, sizeof(a));
    a[0].addr = IP(127, 0, 0, 1);
    a[1].addr = IP(192, 168, 1, 20);
    a[2].addr = 0;
    a[3].addr = IP(10, 0, 0, 1);

    bala_remote_urls_t u;
    CHECK_INT(bala_remote_urls(a, 4, 8080, "ABCD2345", &u), 2);
    CHECK_STR(u.url[0], "http://192.168.1.20:8080/?k=ABCD2345");
    CHECK_STR(u.url[1], "http://10.0.0.1:8080/?k=ABCD2345");
    CHECK_INT(bala_remote_urls(a, 4, 80, "ABCD2345", &u), 2);
    CHECK_STR(u.url[0], "http://192.168.1.20/?k=ABCD2345");
    CHECK_INT(bala_remote_urls(a, 1, 80, "ABCD2345", &u), 0);
}

static void test_state_machine(void)
{
    fresh();
    CHECK_INT(bala_remote_code(&R), 0);
    bala_remote_tick(&R);
    CHECK_INT(F.listens, 0);

    bala_remote_switch(&R, true, "");
    CHECK_INT(bala_remote_code(&R), 1);
    CHECK(logged("remote on"));
    char row[96];
    CHECK_STR(bala_remote_row(&R, row, sizeof(row)), "remote: waiting for network");

    bala_remote_tick(&R);
    CHECK_INT(F.listens, 0);

    add_addr("wlan0", IP(192, 168, 1, 20));
    F.now += BALA_REMOTE_ADDR_POLL_MS;
    bala_remote_tick(&R);
    CHECK_INT(F.listens, 1);
    CHECK_INT(bala_remote_code(&R), 2);
    CHECK_INT(F.nouts, 1);
    CHECK(strstr(F.outs[0], "http://192.168.1.20:8080/?k=") != NULL);
    CHECK(strstr(F.outs[0], bala_remote_row(&R, row, sizeof(row)) + 7) != NULL);
    for (int i = 0; i < F.nlogs; i++) CHECK(strstr(F.logs[i], drive_remote_token(&R.dr)) == NULL);

    F.naddrs = 0;
    int before = F.zero_posts;
    F.now += BALA_REMOTE_ADDR_POLL_MS;
    bala_remote_tick(&R);
    CHECK_INT(bala_remote_code(&R), 1);
    CHECK_INT(F.unlistens, 1);
    CHECK_INT(F.zero_posts, before + 1);
    CHECK(logged("no address"));

    bala_remote_switch(&R, false, "off");
    CHECK_INT(bala_remote_code(&R), 0);
    CHECK_STR(bala_remote_row(&R, row, sizeof(row)), "remote: off");
}

static void test_listen_errors(void)
{
    fresh();
    add_addr("wlan0", IP(192, 168, 1, 20));
    F.listen_rc = -EADDRINUSE;
    bala_remote_switch(&R, true, "");
    bala_remote_tick(&R);
    char row[96];
    CHECK_INT(F.listens, 1);
    CHECK_STR(bala_remote_row(&R, row, sizeof(row)), "remote: port 8080 in use");
    CHECK_INT(F.nouts, 1);
    CHECK_STR(F.outs[0], "bala: remote: port 8080 in use");

    F.now += 1000;
    bala_remote_tick(&R);
    CHECK_INT(F.listens, 1);
    F.now += 1500;
    bala_remote_tick(&R);
    CHECK_INT(F.listens, 2);
    CHECK_INT(F.nouts, 1);

    F.listen_rc = -ENOMEM;
    F.now += 2500;
    bala_remote_tick(&R);
    CHECK_INT(F.nouts, 2);
    CHECK_STR(F.outs[1], "bala: remote: ENOMEM");
    F.listen_rc = 0;
    F.now += 2500;
    bala_remote_tick(&R);
    CHECK_INT(bala_remote_code(&R), 2);

    fresh();
    add_addr("wlan0", IP(192, 168, 1, 20));
    F.listen_rc = -ENOMEM;
    bala_remote_switch(&R, true, "");
    bala_remote_tick(&R);
    CHECK_STR(bala_remote_row(&R, row, sizeof(row)), "remote: ENOMEM");
    CHECK_INT(R.cmds, 0);
}

static void test_no_entropy(void)
{
    fresh();
    F.entropy_rc = -ENOSYS;
    bala_remote_switch(&R, true, "");
    char row[96];
    CHECK_INT(bala_remote_code(&R), 0);
    CHECK_STR(bala_remote_row(&R, row, sizeof(row)), "remote: no entropy");
    CHECK_INT(F.nouts, 1);
    CHECK_STR(F.outs[0], "bala: remote: no entropy");
    add_addr("wlan0", IP(192, 168, 1, 20));
    bala_remote_tick(&R);
    CHECK_INT(F.listens, 0);
    bala_remote_switch(&R, false, "off");
    CHECK_STR(bala_remote_row(&R, row, sizeof(row)), "remote: off");
}

static httpd_request_t req_of(const char *query)
{
    httpd_request_t r;
    httpd_request_init(&r);
    r.query = query;
    r.path = "/c";
    return r;
}

static void up(void)
{
    fresh();
    add_addr("wlan0", IP(192, 168, 1, 20));
    bala_remote_switch(&R, true, "");
    bala_remote_tick(&R);
}

static void test_handlers(void)
{
    up();
    char q[96];
    const char *tok = drive_remote_token(&R.dr);

    httpd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    snprintf(q, sizeof(q), "k=%s&s=0.5&t=-0.25&q=1&c=a", tok);
    httpd_request_t rq = req_of(q);
    bala_remote_h_cmd(&rq, &resp, &R);
    CHECK_INT(resp.status, 200);
    CHECK_INT(F.posts, 1);
    CHECK(fabsf(F.last_speed - 0.5f) < 1e-6f);
    CHECK(fabsf(F.last_turn + 0.25f) < 1e-6f);
    CHECK_INT(bala_remote_code(&R), 3);
    CHECK_STR(resp.content_type, "application/json");
    CHECK(strstr(resp.body, "\"drv\":1") != NULL);

    memset(&resp, 0, sizeof(resp));
    snprintf(q, sizeof(q), "k=%s&s=0.5&t=0&q=2&c=b", tok);
    rq = req_of(q);
    bala_remote_h_cmd(&rq, &resp, &R);
    CHECK_INT(resp.status, 409);
    CHECK_INT(F.posts, 1);

    memset(&resp, 0, sizeof(resp));
    snprintf(q, sizeof(q), "k=%s&s=0&t=0&a=r90&q=3&c=a", tok);
    rq = req_of(q);
    bala_remote_h_cmd(&rq, &resp, &R);
    CHECK_INT(resp.status, 200);
    CHECK_INT(F.tricks, 1);
    CHECK_INT(F.last_trick, BALA_TRICK_TURN_R90);

    memset(&resp, 0, sizeof(resp));
    rq = req_of("k=WRONGTOK&s=0&t=0&q=9&c=a");
    bala_remote_h_cmd(&rq, &resp, &R);
    CHECK_INT(resp.status, 403);
    CHECK(resp.body == NULL);

    memset(&resp, 0, sizeof(resp));
    snprintf(q, sizeof(q), "k=%s&c=a", tok);
    rq = req_of(q);
    bala_remote_h_status(&rq, &resp, &R);
    CHECK_INT(resp.status, 200);
    CHECK(strstr(resp.body, "\"mode\":") != NULL);

    memset(&resp, 0, sizeof(resp));
    rq = req_of("");
    bala_remote_h_status(&rq, &resp, &R);
    CHECK(resp.status == 403 || resp.status == 400);
    CHECK_INT(R.rej > 0, 1);

    memset(&resp, 0, sizeof(resp));
    bala_remote_h_actions(&rq, &resp, &R);
    CHECK_INT(resp.status, 200);
    CHECK(strstr(resp.body, "\"spin\"") != NULL);
    char listed[BALA_REMOTE_BODY_MAX];
    CHECK(drive_remote_actions_json(bala_remote_actions, BALA_REMOTE_ACTIONS, listed, sizeof(listed)) > 0);
    CHECK_INT(resp.body_len, (int)strlen(listed));
    CHECK(memcmp(resp.body, listed, resp.body_len) == 0);

    memset(&resp, 0, sizeof(resp));
    bala_remote_h_page(&rq, &resp, &R);
    CHECK_INT(resp.status, 404);
    bala_remote_set_page(&R, "/share/bala/remote.html");
    memset(&resp, 0, sizeof(resp));
    bala_remote_h_page(&rq, &resp, &R);
    CHECK(resp.file_path != NULL);
    CHECK(strncmp(resp.content_type, "text/html", 9) == 0);
}

static void test_driver_lost_and_shutdown(void)
{
    up();
    char q[96];
    snprintf(q, sizeof(q), "k=%s&s=1&t=0&q=1&c=a", drive_remote_token(&R.dr));
    httpd_request_t rq = req_of(q);
    httpd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    bala_remote_h_cmd(&rq, &resp, &R);
    CHECK_INT(bala_remote_code(&R), 3);

    int zeros = F.zero_posts;
    F.now += DRIVE_REMOTE_LEASE_MS + 10;
    bala_remote_tick(&R);
    CHECK_INT(bala_remote_code(&R), 2);
    CHECK_INT(F.zero_posts, zeros + 1);
    CHECK(logged("driver lost"));

    memset(&resp, 0, sizeof(resp));
    snprintf(q, sizeof(q), "k=%s&s=1&t=0&q=2&c=a", drive_remote_token(&R.dr));
    rq = req_of(q);
    bala_remote_h_cmd(&rq, &resp, &R);
    CHECK_INT(bala_remote_code(&R), 3);

    zeros = F.zero_posts;
    bala_remote_shutdown(&R, "exit");
    CHECK_INT(F.zero_posts, zeros + 1);
    CHECK_INT(F.last_speed == 0.0f && F.last_turn == 0.0f, 1);
    CHECK(logged("remote off (exit)"));
    CHECK_INT(bala_remote_code(&R), 0);
    bala_remote_shutdown(&R, "exit");
    CHECK_INT(F.zero_posts, zeros + 1);
}

static void test_status_json(void)
{
    bala_remote_status_t st;
    memset(&st, 0, sizeof(st));
    st.tilt = -1.26f;
    st.trim = 0.04f;
    st.heading = 359.95f;
    st.speed = 0.5f;
    st.turn = -0.333f;
    st.trick = BALA_TRICK_SPIN_R360;
    st.why = BALA_TRICK_BUSY;
    st.bat = 87;
    char out[BALA_REMOTE_BODY_MAX];
    int n = bala_remote_status_json(&st, true, 42, out, sizeof(out));
    CHECK(n > 0);
    CHECK((size_t)n == strlen(out));
    CHECK(strstr(out, "\"tilt\":-1.3") != NULL);
    CHECK(strstr(out, "\"heading\":360.0") != NULL);
    CHECK(strstr(out, "\"speed\":0.50") != NULL);
    CHECK(strstr(out, "\"turn\":-0.33") != NULL);
    CHECK(strstr(out, "\"trick\":\"spin\"") != NULL);
    CHECK(strstr(out, "\"why\":\"busy\"") != NULL);
    CHECK(strstr(out, "\"bat\":87") != NULL);
    CHECK(strstr(out, "\"drv\":1") != NULL);
    CHECK(strstr(out, "\"seq\":42") != NULL);

    st.bat = -1;
    st.tilt = NAN;
    st.trick = BALA_TRICK_NONE;
    st.why = BALA_TRICK_OK;
    n = bala_remote_status_json(&st, false, 0, out, sizeof(out));
    CHECK(n > 0);
    CHECK(strstr(out, "\"bat\":null") != NULL);
    CHECK(strstr(out, "\"tilt\":0.0") != NULL);
    CHECK(strstr(out, "\"trick\":\"\"") != NULL);
    CHECK_INT(bala_remote_status_json(&st, false, 0, out, 20), -ENOSPC);
}

static void test_names(void)
{
    for (int i = 0; i < BALA_REMOTE_ACTIONS; i++) {
        bala_trick_id_t id = bala_remote_trick_id(bala_remote_actions[i]);
        CHECK(id != BALA_TRICK_NONE);
        CHECK_STR(bala_remote_trick_name(id), bala_remote_actions[i]);
    }
    CHECK_INT(bala_remote_trick_id("nope"), BALA_TRICK_NONE);
}

static int count_logs(const char *needle)
{
    int n = 0;
    for (int i = 0; i < F.nlogs; i++)
        if (strstr(F.logs[i], needle)) n++;
    return n;
}

static void test_every_exit_posts_one_zero_and_one_log_line(void)
{
    /* toggled off, and the stop or SIGTERM path (shutdown), while listening and driving */
    static const char *const way[] = { "menu", "stop" };
    for (int w = 0; w < 2; w++) {
        up();
        char q[96];
        snprintf(q, sizeof(q), "k=%s&s=1&t=0&q=1&c=a", drive_remote_token(&R.dr));
        httpd_request_t rq = req_of(q);
        httpd_response_t resp;
        memset(&resp, 0, sizeof(resp));
        bala_remote_h_cmd(&rq, &resp, &R);
        int zeros = F.zero_posts, nlogs = F.nlogs;
        if (w == 0) bala_remote_switch(&R, false, way[w]);
        else bala_remote_shutdown(&R, way[w]);
        CHECK_INT(F.zero_posts, zeros + 1);
        CHECK_INT(F.nlogs, nlogs + 1);
        char line[48];
        snprintf(line, sizeof(line), "bala: remote off (%s)", way[w]);
        CHECK_INT(count_logs(line), 1);
    }

    /* a listen error */
    fresh();
    add_addr("wlan0", IP(192, 168, 1, 20));
    F.listen_rc = -EADDRINUSE;
    bala_remote_switch(&R, true, "");
    int zeros = F.zero_posts;
    bala_remote_tick(&R);
    CHECK_INT(F.zero_posts, zeros + 1);
    CHECK_INT(count_logs("bala: remote off (listen)"), 1);
    F.now += 2500;
    bala_remote_tick(&R);
    CHECK_INT(F.zero_posts, zeros + 1);
    CHECK_INT(count_logs("bala: remote off (listen)"), 1);

    /* the end of every address, listening */
    up();
    zeros = F.zero_posts;
    F.naddrs = 0;
    F.now += 1500;
    bala_remote_tick(&R);
    CHECK_INT(F.zero_posts, zeros + 1);
    CHECK_INT(count_logs("bala: remote off (no address)"), 1);

    /* a driver lease that expires: one line, one zero */
    up();
    char q[96];
    snprintf(q, sizeof(q), "k=%s&s=1&t=0&q=1&c=a", drive_remote_token(&R.dr));
    httpd_request_t rq = req_of(q);
    httpd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    bala_remote_h_cmd(&rq, &resp, &R);
    zeros = F.zero_posts;
    F.now += DRIVE_REMOTE_LEASE_MS + 10;
    bala_remote_tick(&R);
    CHECK_INT(F.zero_posts, zeros + 1);
    CHECK_INT(count_logs("bala: remote driver lost"), 1);
}

static void test_addresses_are_polled_about_once_a_second(void)
{
    up();
    F.addr_calls = 0;
    for (int i = 0; i < 50; i++) {
        F.now += 20;
        bala_remote_tick(&R);
    }
    CHECK(F.addr_calls <= 2);
    F.now += 1500;
    bala_remote_tick(&R);
    CHECK(F.addr_calls >= 1);
}

typedef struct { bala_cmd_t cmd; uint32_t now; } cmd_glue_t;

static uint32_t cg_now(void *c) { return ((cmd_glue_t *)c)->now; }
static int cg_listen(void *c, uint16_t p) { (void)c; (void)p; return 0; }
static void cg_unlisten(void *c) { (void)c; }
static int cg_addrs(void *c, bala_net_addr_t *o, int m) { (void)c; (void)o; (void)m; return 0; }
static int cg_entropy(void *c, uint8_t *b, size_t n)
{
    (void)c;
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(i + 3);
    return 0;
}
static void cg_post(void *c, float s, float t)
{
    cmd_glue_t *g = c;
    bala_cmd_post(&g->cmd, BALA_SRC_REMOTE, s, t, g->now);
}
static void cg_trick(void *c, bala_trick_id_t id)
{
    cmd_glue_t *g = c;
    bala_cmd_trick(&g->cmd, BALA_SRC_REMOTE, id, g->now);
}
static void cg_line(void *c, const char *l) { (void)c; (void)l; }

static void test_a_remote_trick_is_aborted_when_the_remote_goes_silent(void)
{
    cmd_glue_t g;
    memset(&g, 0, sizeof(g));
    bala_cmd_init(&g.cmd, BALA_CMD_TIMEOUT_MS);
    g.now = 1000;
    bala_remote_ops_t ops = {
        .ctx = &g, .now_ms = cg_now, .listen = cg_listen, .unlisten = cg_unlisten,
        .addrs = cg_addrs, .entropy = cg_entropy, .post = cg_post, .trick = cg_trick,
        .log = cg_line, .out = cg_line,
    };
    bala_remote_t rem;
    bala_remote_init(&rem, &ops, 8080);
    bala_remote_switch(&rem, true, "");

    /* The trick is started by the remote's own handler, from a driver's `a=` action. */
    char q[96];
    snprintf(q, sizeof(q), "k=%s&s=0&t=0&a=r90&q=1&c=a", drive_remote_token(&rem.dr));
    httpd_request_t rq = req_of(q);
    httpd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    bala_remote_h_cmd(&rq, &resp, &rem);
    CHECK_INT(resp.status, 200);
    bala_trick_id_t id = bala_cmd_take_trick(&g.cmd);
    CHECK_INT(id, BALA_TRICK_TURN_R90);
    bala_trick_t t;
    bala_trick_init(&t);
    bala_trick_start(&t, id, 0.3f, 0.0f);
    bala_cmd_trick_started(&g.cmd);

    float rate, spd;
    CHECK(bala_trick_step(&t, 0.3f, 0.0f, 0.01f, &rate, &spd));
    g.now += 300;
    CHECK(!bala_cmd_trick_orphaned(&g.cmd, g.now));
    g.now += 1;
    CHECK(bala_cmd_trick_orphaned(&g.cmd, g.now));
    bala_trick_abort(&t);
    CHECK_INT(t.id, BALA_TRICK_NONE);
    CHECK(!bala_trick_step(&t, 0.3f, 0.0f, 0.01f, &rate, &spd) || t.id == BALA_TRICK_NONE);
    CHECK(rate == 0.0f && spd == 0.0f);
}

static void json_of_every_mode(void)
{
    static const bala_trick_id_t tricks[] = { BALA_TRICK_NONE, BALA_TRICK_SPIN_R360 };
    static const bala_trick_reason_t whys[] = { BALA_TRICK_OK, BALA_TRICK_NOT_UPRIGHT, BALA_TRICK_UNKNOWN };
    static const char *const keys[] = { "mode", "motors", "tilt", "trim", "heading", "speed", "turn",
                                        "trick", "why", "bat", "drv", "seq" };
    for (int m = BALA_CALIB; m <= BALA_FAULT; m++) {
        for (int e = 0; e < 3; e++) {
            bala_remote_status_t st;
            memset(&st, 0, sizeof(st));
            st.mode = (bala_mode_t)m;
            st.motors = e != 0;
            st.tilt = e == 1 ? 1e9f : e == 2 ? -99999.9f : 0.0f;
            st.trim = e == 1 ? -1e9f : -99999.9f;
            st.heading = e == 2 ? NAN : 99999.9f;
            st.speed = e == 1 ? -1e9f : 99999.9f;
            st.turn = e == 2 ? INFINITY : -99999.9f;
            st.trick = tricks[e & 1];
            st.why = whys[e];
            st.bat = e == 1 ? 100 : -1;
            char out[BALA_REMOTE_BODY_MAX];
            int n = bala_remote_status_json(&st, e != 0, 4294967295u, out, sizeof(out));
            CHECK(n > 0 && n <= 256);
            cJSON *j = cJSON_Parse(out);
            CHECK(j != NULL);
            if (!j) continue;
            CHECK_INT(cJSON_GetArraySize(j), 12);
            for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) CHECK(cJSON_HasObjectItem(j, keys[k]));
            CHECK_STR(cJSON_GetObjectItem(j, "mode")->valuestring, bala_mode_name((bala_mode_t)m));
            CHECK(cJSON_IsNumber(cJSON_GetObjectItem(j, "tilt")));
            CHECK(cJSON_IsString(cJSON_GetObjectItem(j, "trick")));
            CHECK(e == 1 ? cJSON_IsNumber(cJSON_GetObjectItem(j, "bat")) : cJSON_IsNull(cJSON_GetObjectItem(j, "bat")));
            cJSON_Delete(j);
        }
    }
}

static void test_status_json_parses_back_in_every_mode(void)
{
    json_of_every_mode();
}

static void test_the_token_reaches_neither_the_log_the_status_nor_the_telemetry(void)
{
    up();
    const char *tok = drive_remote_token(&R.dr);
    char q[96];
    snprintf(q, sizeof(q), "k=%s&s=0.5&t=0&q=1&c=a", tok);
    httpd_request_t rq = req_of(q);
    httpd_response_t resp;
    memset(&resp, 0, sizeof(resp));
    bala_remote_h_cmd(&rq, &resp, &R);
    CHECK(strstr(resp.body, tok) == NULL);
    memset(&resp, 0, sizeof(resp));
    snprintf(q, sizeof(q), "k=%s&c=a", tok);
    rq = req_of(q);
    bala_remote_h_status(&rq, &resp, &R);
    CHECK(strstr(resp.body, tok) == NULL);
    memset(&resp, 0, sizeof(resp));
    bala_remote_h_actions(&rq, &resp, &R);
    CHECK(strstr(resp.body, tok) == NULL);

    bala_snap_t sn;
    memset(&sn, 0, sizeof(sn));
    sn.mode = BALA_RUN;
    sn.remote = (uint8_t)bala_remote_code(&R);
    sn.rcmd = R.cmds;
    sn.rrej = R.rej;
    char line[BALA_LOG_LINE_MAX];
    CHECK(bala_log_line(&sn, line, sizeof(line)) > 0);
    CHECK(strstr(line, tok) == NULL);
    CHECK(strstr(line, "remote=drive") != NULL);

    bala_remote_shutdown(&R, "stop");
    for (int i = 0; i < F.nlogs; i++) CHECK(strstr(F.logs[i], tok) == NULL);
    CHECK_INT(F.nouts, 1);
}

int main(void)
{
    test_urls();
    test_state_machine();
    test_listen_errors();
    test_no_entropy();
    test_handlers();
    test_driver_lost_and_shutdown();
    test_status_json();
    test_names();
    test_every_exit_posts_one_zero_and_one_log_line();
    test_addresses_are_polled_about_once_a_second();
    test_a_remote_trick_is_aborted_when_the_remote_goes_silent();
    test_status_json_parses_back_in_every_mode();
    test_the_token_reaches_neither_the_log_the_status_nor_the_telemetry();
    return t_report("test_bala_remote");
}
