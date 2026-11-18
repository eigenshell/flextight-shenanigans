/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_target: target.txt parse and format, GET's write-only view, a PUT
 * body merged (the rules of the archive plan's A1), the refusals. */
#include <string.h>

#include "sc_target.h"
#include "test/ftest.h"

int main(void) {
  sc_target t, m;
  char r[SC_REASON_MAX], text[1024];
  const char* file =
    "url=https://nas.lan/dav\nuser=scan\npassword=pw\n"
    "resume=content-range\n";
  CHECK(sc_target_parse(file, strlen(file), &t, r) == 0);
  CHECK(t.resume == SC_RESUME_CONTENT_RANGE);
  sc_target_format(&t, true, text, sizeof text);
  CHECK(strcmp(text, file) == 0);
  /* GET's view: never the password */
  sc_target_format(&t, false, text, sizeof text);
  CHECK(strcmp(text,
               "url=https://nas.lan/dav\nuser=scan\npassword=set\n"
               "resume=content-range\n") == 0);
  /* too small: nothing */
  CHECK(sc_target_format(&t, true, text, 10) == 0 && text[0] == 0);
  /* a PUT without password keeps it; the same url keeps resume */
  const char* keep = "url=https://nas.lan/dav\nuser=scan\n";
  CHECK(sc_target_merge(&t, keep, strlen(keep), &m, r) == 0);
  CHECK(strcmp(m.password, "pw") == 0 && m.resume == SC_RESUME_CONTENT_RANGE);
  /* a new password (spaces allowed) keeps resume too */
  const char* pw = "password=open sesame\n";
  CHECK(sc_target_merge(&t, pw, strlen(pw), &m, r) == 0);
  CHECK(strcmp(m.password, "open sesame") == 0);
  CHECK(m.resume == SC_RESUME_CONTENT_RANGE);
  /* a new user resets resume */
  const char* user = "user=other\n";
  CHECK(sc_target_merge(&t, user, strlen(user), &m, r) == 0);
  CHECK(m.resume == SC_RESUME_UNTESTED && strcmp(m.url, t.url) == 0);
  /* empty password clears; a new url resets resume */
  const char* change = "url=https://other/dav\nuser=scan\npassword=\n";
  CHECK(sc_target_merge(&t, change, strlen(change), &m, r) == 0);
  CHECK(m.password[0] == 0 && m.resume == SC_RESUME_UNTESTED);
  sc_target_format(&m, false, text, sizeof text);
  CHECK(strstr(text, "password=unset\n") != NULL);
  /* refusals, the reasons of A1; none holds the value */
  const char* bad[] = {"url=ftp://x\nuser=a\n",
                       "url=https://x/\nuser=a:b\n",
                       "url=https://x/\nuser=a\nsecret=1\n",
                       "password=p\x01w\n",
                       "resume=none\n",
                       "user\n",
                       "url=https://x/a b\n"};
  const char* why[] = {"url: http(s)://host[:port]/path, printable, no spaces",
                       "user: printable, no ':'",
                       "secret: not a target key",
                       "password: printable",
                       "resume: set by the Test only",
                       "a line without '='",
                       "url: http(s)://host[:port]/path, printable, no spaces"};
  for(int i = 0; i < 7; i++) {
    CHECK(sc_target_merge(&t, bad[i], strlen(bad[i]), &m, r) == -1);
    CHECK(strcmp(r, why[i]) == 0);
  }
  /* too long */
  char longer[400] = "user=";
  memset(longer + 5, 'u', 200);
  longer[205] = '\n';
  CHECK(sc_target_merge(&t, longer, strlen(longer), &m, r) == -1);
  CHECK(strcmp(r, "user: too long") == 0);
  /* the file: resume words, unknown words refused */
  const char* words[] = {"untested", "none", "content-range", "tus"};
  for(int i = 0; i < 4; i++) {
    CHECK(strcmp(sc_target_resume_word((sc_resume_dialect)i), words[i]) == 0);
    snprintf(text, sizeof text, "url=\nuser=\npassword=\nresume=%s\n",
             words[i]);
    CHECK(sc_target_parse(text, strlen(text), &t, r) == 0);
    CHECK(t.resume == (sc_resume_dialect)i);
  }
  /* the dropped dialect (X-Update-Range): loads as untested */
  const char* dropped = "url=\nuser=\npassword=\nresume=x-update-range\n";
  CHECK(sc_target_parse(dropped, strlen(dropped), &t, r) == 0);
  CHECK(t.resume == SC_RESUME_UNTESTED);
  const char* odd = "resume=maybe\n";
  CHECK(sc_target_parse(odd, strlen(odd), &t, r) == -1);
  /* length bounds the text: past it is not read */
  CHECK(sc_target_parse("user=ab\nsecret=1\n", 8, &t, r) == 0);
  CHECK(strcmp(t.user, "ab") == 0);
  /* an empty file: nothing saved */
  CHECK(sc_target_parse("", 0, &t, r) == 0 && t.url[0] == 0);
  CHECK(t.resume == SC_RESUME_UNTESTED);
  sc_target_format(&t, false, text, sizeof text);
  CHECK(strcmp(text, "url=\nuser=\npassword=unset\nresume=untested\n") == 0);
  /* the connection list: parse, GET's view, the file, a PUT body */
  sc_connections list;
  const char* file2 =
    "conn=home\nname=Home NAS\nurl=https://nas.lan/dav\nuser=hugo\n"
    "password=pw\nresume=content-range\n\n"
    "conn=office\nname=Office\nurl=https://cloud.example/dav\nuser=hugo\n"
    "password=\nresume=untested\n\n";
  CHECK(sc_connections_parse(file2, strlen(file2), &list, r) == 0);
  CHECK(list.count == 2 && strcmp(list.items[0].id, "home") == 0);
  CHECK(sc_connections_find(&list, "office") == &list.items[1]);
  CHECK(sc_connections_find(&list, "nope") == NULL);
  sc_connections_format(&list, false, text, sizeof text);
  CHECK(strstr(text, "conn=office\nname=Office\n") != NULL);
  CHECK(strstr(text, "password=unset\n") != NULL && strstr(text, "pw") == NULL);
  /* the file the formatter writes reads back (records end with a blank line) */
  sc_connections back;
  size_t written = sc_connections_format(&list, true, text, sizeof text);
  CHECK(written > 0 && sc_connections_parse(text, written, &back, r) == 0);
  CHECK(back.count == list.count &&
        strcmp(back.items[0].id, list.items[0].id) == 0);
  const char* add = "name=Carry\nurl=https://x/dav\nuser=u\n";
  CHECK(sc_connections_put(&list, "carry", add, strlen(add), r) == 0);
  CHECK(strcmp(sc_connections_find(&list, "carry")->target.password, "") == 0);
  const char* carry_password = "password=secret\n";
  const char* carry_url = "url=https://y/dav\n";
  CHECK(sc_connections_put(&list, "carry", carry_password,
                           strlen(carry_password), r) == 0);
  CHECK(sc_connections_put(&list, "carry", carry_url, strlen(carry_url), r) ==
        0);
  CHECK(sc_connections_find(&list, "carry")->target.resume ==
        SC_RESUME_UNTESTED);
  CHECK(sc_connection_id_ok("home") &&
        !sc_connection_id_ok("-home") &&
        !sc_connection_id_ok("Home") &&
        !sc_connection_id_ok(""));
  CHECK(sc_connections_remove(&list, "office") == 0 && list.count == 2);
  CHECK(sc_connections_remove(&list, "office") == -1);
  const char* bad2[] = {"name=x\n", "url=https://x/\n", "conn=x\n"};
  const char* why2[] = {"url: required", "name: required", "conn: in the path"};
  for(int i = 0; i < 3; i++) {
    sc_connections l2;
    memset(&l2, 0, sizeof l2);
    CHECK(sc_connections_put(&l2, "x", bad2[i], strlen(bad2[i]), r) == -1);
    CHECK(strcmp(r, why2[i]) == 0);
  }
  CHECK(sc_connections_parse("conn=a\nname=A\nurl=https://a/\nconn=a\n",
                             strlen("conn=a\nname=A\nurl=https://a/\nconn=a\n"),
                             &list, r) == -1 &&
        strcmp(r, "conn: duplicate") == 0);
  return TEST_DONE();
}
