# qx — the scan client from a command line

`qx` drives the scan server through the same HTTP API the page uses
(`sancho/posix/README.md`, "API"), so a script can do what the page does.
It never reaches the scanner any other way: no scan server code, no SCSI
(`quixote/sancho-only-over-http.sh` checks it). Phase 1 of issue #161:
status, watch and stop; scanning comes later.

```
make -C quixote/cli            # ./qx (needs mbedTLS 3.6, as ftwebd does)
qx --sancho https://scanner.local:8080 status
qx watch                       # address from SANCHO_URL
qx --take-over stop 7          # stop task 7, taking control from a page
qx stop --queued --json        # drop the queued tasks, a JSON line out
```

| command | API | |
|---|---|---|
| `status` | `GET /api/status` | the version |
| `watch` | `GET /api/tasks/events` | the queue, session and line events as they come, until Ctrl-C; a viewer, no session |
| `stop [ID]` | `POST /api/session`, `DELETE /api/tasks/ID`, `DELETE /api/session` | task ID, or every running or waiting task |
| `stop --queued` | `DELETE /api/tasks?state=queued` | the queued tasks |

`stop` holds a session for as long as it runs: it claims control (409:
another page or client is in control, exit 3, unless `--take-over`, which
ends that one's job as the page's Take over does), and releases it at the
end, on Ctrl-C and on SIGTERM too; while a stopped task winds down it asks
again (each request keeps the session alive) for up to 10 s.

`--json` writes one event per line on stdout (`{"event":"queue","id":12,
"data":{...}}`, `{"event":"stop","id":7,"was":"stopping"}`); what `qx` is
doing goes to stderr. Exit codes: 0 done, 1 failed, 2 bad command line, 3
another page or client is in control, 4 the scan server unreachable or its
certificate refused.

## Trust

The scan server's certificate is self-signed. The first connection to a host keeps
the certificate's SHA-256 in `$XDG_CONFIG_HOME/qx/known_sanchos` (else
`~/.config/qx/known_sanchos`), one `host sha256` line per host; a
different certificate later is refused (exit 4). `--fingerprint SHA`
trusts only that certificate (hex, colons allowed) and keeps it, e.g.
after the scan server made a new one. `http://` is refused unless `--no-tls` says
it is meant (ftwebd_simulated, tests).

## Parts

`qx_cli_http` (HTTP/1.1 replies: length, chunked, until close) and
`qx_cli_sse` (the event stream) read bytes as they come, in any split;
`qx_cli_address`, `qx_cli_trust`, `qx_cli_connection` (TCP and mbedTLS),
`qx_cli_client` (requests over one kept connection), `qx_cli_session`.
JSON is the engine's reader (`qx_json`). `make test` runs the readers'
tests; `tests/test_cli.py` runs `qx` against ftwebd_simulated.
