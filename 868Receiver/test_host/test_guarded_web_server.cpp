/**
 * @file test_guarded_web_server.cpp
 * @brief Host tests of lib/GuardedWebServer: request parsing (request line, headers, query and
 *        form arguments, Content-Length), the size limits, the request deadline, route matching and
 *        the raw upload states. The real GuardedWebServer.cpp runs against scripted in-memory
 *        sockets (stubs/Network.h) and the fake millis(): a wait (delay()) moves the clock.
 */

#include "test.h"
#include "GuardedWebServer.h"
#include <string>
#include <vector>

namespace {

GuardedWebServer* g_srv = nullptr;
int g_hits = 0;                 // handlers called, by which one
int g_hitA = 0, g_hitB = 0, g_hitC = 0, g_hitNf = 0, g_hitDone = 0;

void hA() { g_hits++; g_hitA++; g_srv->send(200, "text/plain", "A"); }
void hB() { g_hits++; g_hitB++; g_srv->send(200, "text/plain", "B"); }
void hC() { g_hits++; g_hitC++; g_srv->send(200, "text/plain", "C"); }
void hNf() { g_hits++; g_hitNf++; g_srv->send(404, "text/plain", "NF"); }
void hDone() {
    g_hits++;
    g_hitDone++;
    g_srv->send(200, "text/plain", g_srv->hasRaw() ? "raw" : "plain");
}

void hHdr() {
    g_hits++;
    g_srv->sendHeader("X-Ok", "1");
    g_srv->sendHeader("X-Bad", "a\r\nInjected: 1");     // refused: no header injection
    g_srv->sendHeader("X-Bad\n", "v");
    g_srv->sendHeader("X-First", "f", true);
    for (int i = 0; i < 10; i++) g_srv->sendHeader(("E" + std::to_string(i)).c_str(), std::to_string(i).c_str());
    g_srv->send(200, "text/plain", "H");
}

struct RawEv {
    int status;
    size_t total, cur;
};
std::vector<RawEv> g_rawEvents;
std::string g_rawData;
void hRaw() {
    HTTPRaw& r = g_srv->raw();
    g_rawEvents.push_back({(int)r.status, r.totalSize, r.currentSize});
    if (r.status == RAW_WRITE) g_rawData.append((const char*)r.buf, r.currentSize);
}

void reset() {
    hostNetReset();
    g_hits = g_hitA = g_hitB = g_hitC = g_hitNf = g_hitDone = 0;
    g_rawEvents.clear();
    g_rawData.clear();
}

/** Queue a request, let the server handle it once, return the socket (out = the reply). */
std::shared_ptr<HostSocket> serve(GuardedWebServer& s, const std::string& req, bool peerClosed = false) {
    g_srv = &s;
    auto sock = hostNetQueue(req);
    sock->peerClosed = peerClosed;
    s.handleClient();
    return sock;
}

bool status(const std::shared_ptr<HostSocket>& s, const char* code) {
    return s->out.compare(0, 9 + strlen(code), std::string("HTTP/1.1 ") + code) == 0;
}

std::string get(const std::string& target, const std::string& headers = "") {
    return "GET " + target + " HTTP/1.1\r\n" + headers + "\r\n";
}

std::string post(const std::string& target, const std::string& body, const std::string& type = "",
                 long contentLength = -1) {
    const long cl = contentLength < 0 ? (long)body.size() : contentLength;
    std::string h = "POST " + target + " HTTP/1.1\r\nContent-Length: " + std::to_string(cl) + "\r\n";
    if (!type.empty()) h += "Content-Type: " + type + "\r\n";
    return h + "\r\n" + body;
}

const char* const kForm = "application/x-www-form-urlencoded";

bool has(const GuardedWebServer& s, const std::string& key) { return s.hasArg(key.c_str()); }

/** A server with the routes /a (GET), /b (any method) and a not-found handler. */
void basicRoutes(GuardedWebServer& s) {
    s.on("/a", HTTP_GET, hA);
    s.on("/b", HTTP_ANY, hB);
    s.onNotFound(hNf);
}

}  // namespace

/* ---- routes ---------------------------------------------------------------------------------- */

TEST(gws_route_matching_exact_path_and_method) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    s.on("/a", HTTP_POST, hC);
    CHECK(status(serve(s, get("/a")), "200"));
    CHECK_EQ(g_hitA, 1);
    serve(s, post("/a", "x"));                       // same URI, other method: the second route
    CHECK_EQ(g_hitC, 1);
    serve(s, "PUT /a HTTP/1.1\r\nContent-Length: 0\r\n\r\n");   // no route for PUT /a
    CHECK_EQ(g_hitNf, 1);
    CHECK_EQ(g_hits, 3);
}

TEST(gws_route_http_any_matches_every_method) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const char* const methods[] = {"GET", "POST", "PUT", "DELETE", "PATCH", "HEAD", "OPTIONS"};
    for (const char* m : methods) {
        serve(s, std::string(m) + " /b HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    }
    CHECK_EQ(g_hitB, 7);
    CHECK_EQ(g_hitNf, 0);
}

TEST(gws_route_first_match_wins_and_any_is_not_special) {
    reset();
    GuardedWebServer s;
    s.on("/x", HTTP_ANY, hA);
    s.on("/x", HTTP_GET, hB);
    serve(s, get("/x"));
    CHECK_EQ(g_hitA, 1);
    CHECK_EQ(g_hitB, 0);
}

TEST(gws_route_is_exact_path_without_query) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    serve(s, get("/a?x=1&y=2"));                     // the query is not part of the path
    CHECK_EQ(g_hitA, 1);
    const char* const miss[] = {"/a/", "/A", "/", "/ab", "/a%20", "//a", "a", "/a#x", "/b/c", ""};
    int n = 0;
    for (const char* p : miss) {
        serve(s, get(p));
        n++;
        CHECK_EQ(g_hitNf, n);
    }
    CHECK_EQ(g_hitA, 1);
}

TEST(gws_no_notfound_handler_gives_default_404) {
    reset();
    GuardedWebServer s;
    s.on("/a", HTTP_GET, hA);
    auto sock = serve(s, get("/zzz"));
    CHECK(status(sock, "404"));
    CHECK(sock->out.find("\r\n\r\nNot found") != std::string::npos);
    CHECK_EQ(g_hits, 0);
}

TEST(gws_route_table_limit) {
    reset();
    GuardedWebServer s;
    static std::vector<std::string> uris;
    uris.clear();
    for (int i = 0; i < GWS_MAX_ROUTES + 1; i++) uris.push_back("/r" + std::to_string(i));   // stable c_str()
    for (const auto& u : uris) s.on(u.c_str(), HTTP_GET, hA);
    s.onNotFound(hNf);
    serve(s, get(uris[GWS_MAX_ROUTES - 1]));
    CHECK_EQ(g_hitA, 1);
    serve(s, get(uris[GWS_MAX_ROUTES]));             // the one too many is not registered
    CHECK_EQ(g_hitNf, 1);
}

/* ---- request line ---------------------------------------------------------------------------- */

TEST(gws_malformed_request_line_is_dropped_silently) {
    const char* const bad[] = {"\r\n\r\n", "GET\r\n\r\n", "GET /a\r\n\r\n", "GETX\r\n\r\n",
                               "BREW /a HTTP/1.1\r\n\r\n", "get /a HTTP/1.1\r\n\r\n",
                               "/a GET HTTP/1.1\r\n\r\n", " /a HTTP/1.1\r\n\r\n"};
    for (const char* r : bad) {
        reset();
        GuardedWebServer s;
        basicRoutes(s);
        auto sock = serve(s, r);
        CHECK_EQ(g_hits, 0);
        CHECK(sock->out.empty());                    // no reply for this kind of garbage
    }
}

TEST(gws_lf_only_line_ends_and_stray_cr) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    serve(s, "GET /a HTTP/1.1\nHost: x\n\n");
    CHECK_EQ(g_hitA, 1);
    CHECK_STR(s.hostHeader().c_str(), "x");
    serve(s, "GET /a HTTP/1.1\r\r\nHost: y\r\n\r\n");
    CHECK_EQ(g_hitA, 2);
}

TEST(gws_overlong_request_line_gets_414) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    auto sock = serve(s, "GET /" + std::string(GWS_MAX_LINE_LEN + 10, 'a') + " HTTP/1.1\r\n\r\n");
    CHECK(status(sock, "414"));
    CHECK_EQ(g_hits, 0);
}

TEST(gws_overlong_line_without_newline_gets_414) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    auto sock = serve(s, std::string(GWS_MAX_LINE_LEN + 1, 'G'));     // never ends: the cap stops it
    CHECK(status(sock, "414"));
    CHECK_EQ(g_hits, 0);
}

TEST(gws_request_line_length_boundary) {
    // The whole request line may be GWS_MAX_LINE_LEN bytes; the URI limit (path + query) is lower.
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    std::string line = "GET / HTTP/1.1";
    line += std::string(GWS_MAX_LINE_LEN - line.size(), ' ');         // exactly the limit, tail ignored
    auto sock = serve(s, line + "\r\n\r\n");
    CHECK_EQ(g_hitNf, 1);                                             // not rejected: "/" is just unknown
    CHECK(!status(sock, "414"));
}

TEST(gws_uri_length_limit) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    auto sock = serve(s, get("/" + std::string(GWS_MAX_URI_LEN - 1, 'a')));      // path = limit
    CHECK_EQ(g_hitNf, 1);
    CHECK(!status(sock, "414"));
    sock = serve(s, get("/" + std::string(GWS_MAX_URI_LEN, 'a')));               // one more
    CHECK(status(sock, "414"));
    CHECK_EQ(g_hitNf, 1);
    // path and query are counted together, the '?' is not
    sock = serve(s, get("/a?" + std::string(GWS_MAX_URI_LEN - 2, 'q')));         // 2 + limit-2 = limit
    CHECK(!status(sock, "414"));
    sock = serve(s, get("/a?" + std::string(GWS_MAX_URI_LEN - 1, 'q')));         // one over
    CHECK(status(sock, "414"));
}

/* ---- headers --------------------------------------------------------------------------------- */

TEST(gws_collected_headers_are_case_insensitive_and_trimmed) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const char* const keys[] = {"X-Test", "Origin"};
    s.collectHeaders(keys, 2);
    serve(s, get("/a", "authorization:   Bearer abc  \r\nx-TEST:v1\r\nORIGIN: http://h\r\nHost: Example.COM\r\nX-Other: no\r\n"));
    CHECK_EQ(g_hitA, 1);
    CHECK_STR(s.header("Authorization").c_str(), "Bearer abc");
    CHECK_STR(s.header("X-Test").c_str(), "v1");
    CHECK_STR(s.header("x-test").c_str(), "v1");
    CHECK_STR(s.header("Origin").c_str(), "http://h");
    CHECK_STR(s.header("X-Other").c_str(), "");                      // not collected
    CHECK_STR(s.hostHeader().c_str(), "Example.COM");                // Host is always kept
}

TEST(gws_collected_header_limit) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    std::vector<std::string> names;
    for (int i = 0; i < GWS_MAX_HEADERS + 4; i++) names.push_back("H" + std::to_string(i));
    std::vector<const char*> keys;
    for (const auto& n : names) keys.push_back(n.c_str());
    s.collectHeaders(keys.data(), keys.size());
    std::string hdrs;
    for (const auto& n : names) hdrs += n + ": v" + n + "\r\n";
    serve(s, get("/a", hdrs));
    CHECK_EQ(g_hitA, 1);
    // Authorization takes one slot, so H0 .. H(MAX-2) fit and the rest is not collected
    for (int i = 0; i < GWS_MAX_HEADERS - 1; i++) CHECK_STR(s.header(names[i].c_str()).c_str(), ("v" + names[i]).c_str());
    for (int i = GWS_MAX_HEADERS - 1; i < (int)names.size(); i++) CHECK_STR(s.header(names[i].c_str()).c_str(), "");
}

TEST(gws_collect_headers_deduplicates_authorization) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const char* const keys[] = {"authorization", "AUTHORIZATION", "X-A"};
    s.collectHeaders(keys, 3);
    serve(s, get("/a", "Authorization: t\r\nX-A: 1\r\n"));
    CHECK_STR(s.header("Authorization").c_str(), "t");
    CHECK_STR(s.header("X-A").c_str(), "1");
}

TEST(gws_many_uncollected_headers_are_skipped_without_limit_error) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    std::string hdrs;
    for (int i = 0; i < 500; i++) hdrs += "X-Junk-" + std::to_string(i) + ": " + std::string(20, 'j') + "\r\n";
    auto sock = serve(s, get("/a", hdrs));
    CHECK_EQ(g_hitA, 1);
    CHECK(status(sock, "200"));
}

TEST(gws_overlong_header_line_gets_431) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    auto sock = serve(s, get("/a", "X-Long: " + std::string(GWS_MAX_LINE_LEN + 5, 'v') + "\r\n"));
    CHECK(status(sock, "431"));
    CHECK_EQ(g_hits, 0);
}

TEST(gws_header_line_without_colon_ends_the_headers) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const char* const keys[] = {"X-After"};
    s.collectHeaders(keys, 1);
    serve(s, get("/a", "X-Before: 1\r\nnocolon\r\nX-After: 2\r\n"));
    CHECK_EQ(g_hitA, 1);
    CHECK_STR(s.header("X-After").c_str(), "");
}

TEST(gws_request_state_is_reset_between_requests) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    s.collectHeaders(nullptr, 0);            // as web_portal.cpp does: Authorization is always kept
    serve(s, get("/a?q=1", "Authorization: secret\r\nHost: first\r\n"));
    CHECK_STR(s.header("Authorization").c_str(), "secret");
    CHECK(s.hasArg("q"));
    serve(s, get("/a"));
    CHECK_STR(s.header("Authorization").c_str(), "");
    CHECK_STR(s.hostHeader().c_str(), "");
    CHECK(!s.hasArg("q"));
    CHECK_EQ(s.clientContentLength(), 0);
}

/* ---- arguments ------------------------------------------------------------------------------- */

TEST(gws_query_arguments_are_decoded) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    serve(s, get("/a?k%20a=v+w%41&flag&x=1&=empty&y=&z=%zz&t=%4"));
    CHECK_EQ(g_hitA, 1);
    CHECK_STR(s.arg("k a").c_str(), "v wA");
    CHECK(!s.hasArg("flag"));                       // no '=': not an argument
    CHECK_STR(s.arg("x").c_str(), "1");
    CHECK(s.hasArg(""));                            // "=empty" has an empty key
    CHECK_STR(s.arg("").c_str(), "empty");
    CHECK(s.hasArg("y"));
    CHECK_STR(s.arg("y").c_str(), "");
    CHECK_STR(s.arg("z").c_str(), "%zz");           // bad escapes stay as they are
    CHECK_STR(s.arg("t").c_str(), "%4");
    CHECK(!s.hasArg("nope"));
}

TEST(gws_query_argument_limit_leaves_two_slots_for_the_body) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    std::string q;
    for (int i = 0; i < GWS_MAX_ARGS + 4; i++) q += (i ? "&a" : "a") + std::to_string(i) + "=" + std::to_string(i);
    serve(s, get("/a?" + q));
    CHECK_EQ(g_hitA, 1);
    for (int i = 0; i < GWS_MAX_ARGS - 2; i++) CHECK(has(s, "a" + std::to_string(i)));
    for (int i = GWS_MAX_ARGS - 2; i < GWS_MAX_ARGS + 4; i++) CHECK(!has(s, "a" + std::to_string(i)));
}

TEST(gws_form_body_fills_the_remaining_arguments_up_to_the_limit) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    std::string q, body;
    for (int i = 0; i < GWS_MAX_ARGS - 2; i++) q += (i ? "&q" : "q") + std::to_string(i) + "=1";
    for (int i = 0; i < 5; i++) body += (i ? "&b" : "b") + std::to_string(i) + "=2";
    serve(s, post("/b?" + q, body, kForm));
    CHECK_EQ(g_hitB, 1);
    for (int i = 0; i < GWS_MAX_ARGS - 2; i++) CHECK(has(s, "q" + std::to_string(i)));
    CHECK(s.hasArg("b0"));
    CHECK(s.hasArg("b1"));
    CHECK(!s.hasArg("b2"));                         // the table is full
    // the form type may carry parameters
    serve(s, post("/b", "k=v", std::string(kForm) + "; charset=UTF-8"));
    CHECK_STR(s.arg("k").c_str(), "v");
}

TEST(gws_plain_body_is_the_plain_argument) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    serve(s, post("/b", "{\"a\":1}", "application/json"));
    CHECK_STR(s.arg("plain").c_str(), "{\"a\":1}");
    CHECK_EQ(s.clientContentLength(), 7);
    serve(s, post("/b", "k=v"));                    // no Content-Type: plain too, not parsed
    CHECK_STR(s.arg("plain").c_str(), "k=v");
    CHECK(!s.hasArg("k"));
}

/* ---- Content-Length -------------------------------------------------------------------------- */

TEST(gws_post_without_content_length_has_no_body) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    serve(s, "POST /b HTTP/1.1\r\n\r\nignored");
    CHECK_EQ(g_hitB, 1);
    CHECK(!s.hasArg("plain"));
    CHECK_EQ(s.clientContentLength(), 0);
}

TEST(gws_bad_content_length_values_count_as_zero) {
    const char* const bad[] = {"-5", "abc", "", "0", "99999999999", "2147483647", "2147483648"};
    for (const char* v : bad) {
        reset();
        GuardedWebServer s;
        basicRoutes(s);
        auto sock = serve(s, std::string("POST /b HTTP/1.1\r\nContent-Length: ") + v + "\r\n\r\nbody");
        CHECK_EQ(g_hitB, 1);
        CHECK_EQ(s.clientContentLength(), 0);
        CHECK(!s.hasArg("plain"));
        CHECK(status(sock, "200"));
    }
}

TEST(gws_body_size_limit_gets_413_also_for_unknown_uris) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    std::string ok(GWS_MAX_BODY, 'x');
    serve(s, post("/b", ok));
    CHECK_EQ(g_hitB, 1);
    CHECK_EQ((long)s.arg("plain").length(), GWS_MAX_BODY);
    auto sock = serve(s, post("/b", std::string(GWS_MAX_BODY + 1, 'x')));
    CHECK(status(sock, "413"));
    CHECK_EQ(g_hitB, 1);
    sock = serve(s, post("/unknown", "", "", GWS_MAX_BODY + 1));    // refused on the header alone
    CHECK(status(sock, "413"));
    CHECK_EQ(g_hitNf, 0);
    sock = serve(s, post("/unknown", "xy"));                         // small body to an unknown URI is fine
    CHECK_EQ(g_hitNf, 1);
    CHECK_STR(s.arg("plain").c_str(), "xy");
}

TEST(gws_body_shorter_than_content_length_times_out_408) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    // the peer closed early: no wait for the deadline
    unsigned long t0 = millis();
    auto sock = serve(s, post("/b", "abc", "", 10), true);
    CHECK(status(sock, "408"));
    CHECK(millis() - t0 < 100);
    // the peer stays connected and silent: the request deadline ends it
    reset();
    t0 = millis();
    sock = serve(s, post("/b", "abc", "", 10));
    CHECK(status(sock, "408"));
    CHECK(millis() - t0 >= GWS_REQUEST_BUDGET_MS);
    CHECK(millis() - t0 <= GWS_REQUEST_BUDGET_MS + 50);
    CHECK_EQ(g_hits, 0);
}

TEST(gws_multipart_body_is_not_read) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    auto sock = serve(s, post("/b", "--x\r\n", "multipart/form-data; boundary=x", 100000));   // even a huge one
    CHECK_EQ(g_hitB, 1);                            // the handler runs and refuses it
    CHECK(status(sock, "200"));
    CHECK(!s.hasArg("plain"));
    CHECK_EQ(s.clientContentLength(), 100000);
}

TEST(gws_get_body_is_not_read) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    serve(s, "GET /a HTTP/1.1\r\nContent-Length: 4\r\n\r\nabcd");
    CHECK_EQ(g_hitA, 1);
    CHECK(!s.hasArg("plain"));
}

/* ---- deadline -------------------------------------------------------------------------------- */

TEST(gws_stalled_headers_hit_the_request_deadline) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const unsigned long t0 = millis();
    const unsigned long feeds0 = hostWdtFeeds();
    auto sock = serve(s, "GET /a HTTP/1.1\r\nHost: x\r\n");          // never the blank line
    CHECK(status(sock, "408"));
    CHECK_EQ(g_hits, 0);
    CHECK(millis() - t0 >= GWS_REQUEST_BUDGET_MS);
    CHECK(millis() - t0 <= GWS_REQUEST_BUDGET_MS + 50);
    CHECK(hostWdtFeeds() > feeds0);                                  // fed while still inside the deadline
}

TEST(gws_stalled_request_line_hits_the_request_deadline) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const unsigned long t0 = millis();
    auto sock = serve(s, "GET /a HT");
    CHECK(status(sock, "408"));
    CHECK(millis() - t0 >= GWS_REQUEST_BUDGET_MS);
    CHECK(millis() - t0 <= GWS_REQUEST_BUDGET_MS + 50);
}

TEST(gws_connection_closed_mid_request_gets_408_at_once) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const unsigned long t0 = millis();
    auto sock = serve(s, "GET /a HTTP/1.1\r\nHost: x\r\n", true);
    CHECK(status(sock, "408"));
    CHECK(millis() - t0 < 100);
    CHECK_EQ(g_hits, 0);
}

static std::string slowHeaders() {
    std::string h;
    for (int i = 0; i < 40; i++) h += "X-Pad-" + std::to_string(i) + ": " + std::string(90, 'p') + "\r\n";
    return get("/a", h);
}

TEST(gws_slow_loris_is_cut_off_but_a_slow_enough_client_gets_through) {
    // one byte per ms: ~4 kB of headers take longer than the 3 s budget in total
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    const std::string req = slowHeaders();
    REQUIRE(req.size() > GWS_REQUEST_BUDGET_MS);
    g_srv = &s;
    auto sock = hostNetQueue(req);
    sock->visible = 1;
    sock->dripPerMs = 1;
    s.handleClient();
    CHECK(status(sock, "408"));
    CHECK_EQ(g_hits, 0);

    // the same request at 4 bytes per ms fits the budget
    reset();
    GuardedWebServer s2;
    basicRoutes(s2);
    g_srv = &s2;
    sock = hostNetQueue(req);
    sock->visible = 1;
    sock->dripPerMs = 4;
    s2.handleClient();
    CHECK(status(sock, "200"));
    CHECK_EQ(g_hitA, 1);
}

TEST(gws_idle_connection_is_kept_then_closed_without_blocking) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    g_srv = &s;
    auto sock = hostNetQueue("");
    const unsigned long t0 = millis();
    s.handleClient();                               // connected, no data yet: kept, nothing waited
    CHECK_EQ(millis(), t0);
    CHECK_EQ(sock.use_count(), 2);                  // the server still holds it
    hostAdvanceMillis(GWS_MAX_DATA_WAIT_MS - 1);
    s.handleClient();
    CHECK_EQ(sock.use_count(), 2);
    // the data arrives late but inside the window: handled
    sock->in = get("/a");
    sock->visible = sock->in.size();
    s.handleClient();
    CHECK_EQ(g_hitA, 1);
    CHECK_EQ(sock.use_count(), 1);                  // released after the reply

    sock = hostNetQueue("");                        // a client that never sends is dropped after the wait
    s.handleClient();
    CHECK_EQ(sock.use_count(), 2);
    hostAdvanceMillis(GWS_MAX_DATA_WAIT_MS + 1);
    s.handleClient();
    CHECK_EQ(sock.use_count(), 1);
    CHECK_EQ(g_hits, 1);
}

TEST(gws_client_closed_without_data_is_dropped) {
    reset();
    GuardedWebServer s;
    basicRoutes(s);
    g_srv = &s;
    auto sock = hostNetQueue("");
    sock->peerClosed = true;
    s.handleClient();
    CHECK_EQ(sock.use_count(), 1);
    CHECK_EQ(g_hits, 0);
    s.handleClient();                               // nothing queued: no crash, no handler
    CHECK_EQ(g_hits, 0);
}

/* ---- raw upload ------------------------------------------------------------------------------ */

static void rawRoutes(GuardedWebServer& s) {
    s.onRawUpload("/ota", HTTP_POST, hDone, hRaw);
    s.on("/a", HTTP_GET, hA);
    s.onNotFound(hNf);
}

static std::string pattern(size_t n) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; i++) s[i] = (char)(i * 7 + 3);
    return s;
}

TEST(gws_raw_upload_states_and_pieces) {
    reset();
    GuardedWebServer s;
    rawRoutes(s);
    const std::string body = pattern(3000);          // 1436 + 1436 + 128
    auto sock = serve(s, post("/ota", body, "application/octet-stream"));
    REQUIRE(g_rawEvents.size() == 5);
    CHECK_EQ(g_rawEvents[0].status, RAW_START);
    CHECK_EQ(g_rawEvents[0].total, 0);
    CHECK_EQ(g_rawEvents[1].status, RAW_WRITE);
    CHECK_EQ(g_rawEvents[1].cur, GWS_RAW_BUFLEN);
    CHECK_EQ(g_rawEvents[1].total, GWS_RAW_BUFLEN);
    CHECK_EQ(g_rawEvents[2].cur, GWS_RAW_BUFLEN);
    CHECK_EQ(g_rawEvents[2].total, 2 * GWS_RAW_BUFLEN);
    CHECK_EQ(g_rawEvents[3].status, RAW_WRITE);
    CHECK_EQ(g_rawEvents[3].cur, 3000 - 2 * GWS_RAW_BUFLEN);
    CHECK_EQ(g_rawEvents[3].total, 3000);
    CHECK_EQ(g_rawEvents[4].status, RAW_END);
    CHECK_EQ(g_rawEvents[4].total, 3000);
    CHECK_EQ(g_rawEvents[4].cur, 0);
    CHECK(g_rawData == body);
    CHECK_EQ(g_hitDone, 1);                          // the route handler runs after RAW_END
    CHECK(status(sock, "200"));
    CHECK(sock->out.find("\r\n\r\nraw") != std::string::npos);     // hasRaw() was true in it
}

TEST(gws_raw_upload_exact_piece_and_empty_body) {
    reset();
    GuardedWebServer s;
    rawRoutes(s);
    serve(s, post("/ota", pattern(GWS_RAW_BUFLEN)));
    REQUIRE(g_rawEvents.size() == 3);                // START, one WRITE, END
    CHECK_EQ(g_rawEvents[1].status, RAW_WRITE);
    CHECK_EQ(g_rawEvents[2].status, RAW_END);
    CHECK_EQ(g_hitDone, 1);

    reset();
    serve(s, "POST /ota HTTP/1.1\r\n\r\n");           // no Content-Length
    REQUIRE(g_rawEvents.size() == 2);                // START, END
    CHECK_EQ(g_rawEvents[0].status, RAW_START);
    CHECK_EQ(g_rawEvents[1].status, RAW_END);
    CHECK_EQ(g_rawEvents[1].total, 0);
    CHECK_EQ(g_hitDone, 1);
}

TEST(gws_raw_upload_is_exempt_from_the_request_deadline_but_not_from_the_piece_deadline) {
    // 4000 bytes at 1 byte/ms take ~4 s in total (> the 3 s request budget), every piece < 3 s
    reset();
    GuardedWebServer s;
    rawRoutes(s);
    g_srv = &s;
    const std::string head = post("/ota", "", "", 4000);
    const std::string body = pattern(4000);
    auto sock = hostNetQueue(head + body);
    sock->visible = head.size();
    sock->dripPerMs = 1;
    const unsigned long t0 = millis();
    s.handleClient();
    CHECK(millis() - t0 > GWS_REQUEST_BUDGET_MS);
    CHECK_EQ(g_hitDone, 1);
    CHECK(g_rawData == body);
    CHECK_EQ(g_rawEvents.back().status, RAW_END);

    // a piece that stalls (1500 of 3000 bytes sent, then silence) aborts the upload after GWS_RAW_PIECE_MS
    reset();
    GuardedWebServer s2;
    rawRoutes(s2);
    g_srv = &s2;
    const std::string head2 = post("/ota", "", "", 3000);
    sock = hostNetQueue(head2 + pattern(1500));
    const unsigned long t1 = millis();
    s2.handleClient();
    CHECK(millis() - t1 >= GWS_RAW_PIECE_MS);
    CHECK(millis() - t1 <= GWS_RAW_PIECE_MS + 50);
    REQUIRE(g_rawEvents.size() >= 3);
    CHECK_EQ(g_rawEvents[0].status, RAW_START);
    CHECK_EQ(g_rawEvents[1].status, RAW_WRITE);       // the first full piece went through
    CHECK_EQ(g_rawEvents.back().status, RAW_ABORTED);
    CHECK_EQ(g_rawEvents.back().cur, 1500 - GWS_RAW_BUFLEN);
    CHECK_EQ(g_hitDone, 0);                          // the route handler is not called after an abort
    CHECK(sock->out.empty());
}

TEST(gws_raw_upload_aborts_at_once_when_the_connection_drops) {
    reset();
    GuardedWebServer s;
    rawRoutes(s);
    const unsigned long t0 = millis();
    auto sock = serve(s, post("/ota", pattern(100), "", 5000), true);
    CHECK(millis() - t0 < 100);
    REQUIRE(g_rawEvents.size() == 2);                 // START, then the first piece is short: ABORTED
    CHECK_EQ(g_rawEvents[0].status, RAW_START);
    CHECK_EQ(g_rawEvents[1].status, RAW_ABORTED);
    CHECK_EQ(g_rawEvents[1].cur, 100);
    CHECK_EQ(g_hitDone, 0);
    (void)sock;
}

TEST(gws_raw_route_only_for_its_method_and_not_for_multipart) {
    reset();
    GuardedWebServer s;
    rawRoutes(s);
    serve(s, "GET /ota HTTP/1.1\r\n\r\n");            // wrong method: not found, no raw states
    CHECK_EQ(g_hitNf, 1);
    CHECK(g_rawEvents.empty());
    serve(s, post("/ota", "--x", "multipart/form-data; boundary=x"));
    CHECK(g_rawEvents.empty());                      // multipart bodies are never streamed
    CHECK_EQ(g_hitDone, 1);
}

TEST(gws_request_deadline_is_back_after_a_raw_upload) {
    reset();
    GuardedWebServer s;
    rawRoutes(s);
    serve(s, post("/ota", pattern(10)));
    CHECK_EQ(g_hitDone, 1);
    const unsigned long t0 = millis();
    auto sock = serve(s, "GET /a HTTP/1.1\r\nHost: x\r\n");           // stalls
    CHECK(status(sock, "408"));
    CHECK(millis() - t0 <= GWS_REQUEST_BUDGET_MS + 50);
    sock = serve(s, get("/a"));
    CHECK_EQ(g_hitA, 1);
    CHECK(!s.hasRaw());
}

/* ---- responses ------------------------------------------------------------------------------- */

TEST(gws_response_headers_and_injection_guard) {
    reset();
    GuardedWebServer s;
    s.on("/h", HTTP_GET, hHdr);
    auto sock = serve(s, get("/h"));
    CHECK(status(sock, "200"));
    CHECK(sock->out.find("Injected") == std::string::npos);
    CHECK(sock->out.find("X-Bad") == std::string::npos);
    const size_t first = sock->out.find("X-First: f\r\n");
    const size_t ok = sock->out.find("X-Ok: 1\r\n");
    CHECK(first != std::string::npos && ok != std::string::npos && first < ok);   // first = true goes in front
    CHECK(sock->out.find("E3: 3\r\n") != std::string::npos);
    CHECK(sock->out.find("E4: 4\r\n") == std::string::npos);                       // GWS_MAX_RESP_HEADERS = 6
    CHECK(sock->out.find("Content-Length: 1\r\n") != std::string::npos);
    CHECK(sock->out.find("Connection: close\r\n\r\nH") != std::string::npos);
}
