# Issue tracker: Forgejo

Issues and specs for this repo live as issues on the self-hosted Forgejo
repo `eigenshell/flextight-shenanigans`. There is no Forgejo CLI; use its
REST API with curl and jq, the same way `tools/pr.sh` does.

## Setup

```sh
API="$(cat ~/.config/forgejo/url)/api/v1/repos/eigenshell/flextight-shenanigans"
AUTH="Authorization: token $(cat ~/.config/forgejo/issuetoken)"
```

The issue token (`~/.config/forgejo/issuetoken`) has issue read and write; tools/pr.sh uses `~/.config/forgejo/token`.
Send bodies as JSON built with `jq -n --arg`, never by string pasting.

## Conventions

- **Create an issue**: `jq -n --arg t "..." --arg b "..." '{title:$t, body:$b}' | curl -sf -X POST -H "$AUTH" -H 'Content-Type: application/json' -d @- "$API/issues"`
- **Read an issue**: `curl -sf -H "$AUTH" "$API/issues/<n>"` and its comments from `"$API/issues/<n>/comments"`.
- **List issues**: `curl -sf -H "$AUTH" "$API/issues?type=issues&state=open&limit=50&labels=<label>"`, then `jq '[.[] | {number, title, body, labels: [.labels[].name]}]'`.
- **Make an issue a child of a parent**: Forgejo has no sub-issues; put `Part of #<parent>` at the top of the child body and add the child to a task list in the parent body.
- **Comment on an issue**: `jq -n --arg b "..." '{body:$b}' | curl -sf -X POST -H "$AUTH" -H 'Content-Type: application/json' -d @- "$API/issues/<n>/comments"`
- **Apply a label**: `curl -sf -X POST -H "$AUTH" -H 'Content-Type: application/json' -d '{"labels":["<name>"]}' "$API/issues/<n>/labels"` (Forgejo accepts label names here).
- **Remove a label**: look up its id with `curl -sf "$API/labels?limit=50"`, then `curl -sf -X DELETE -H "$AUTH" "$API/issues/<n>/labels/<id>"`.
- **Close**: comment as above, then `curl -sf -X PATCH -H "$AUTH" -H 'Content-Type: application/json' -d '{"state":"closed"}' "$API/issues/<n>"`.

## Pull requests as a triage surface

**PRs as a request surface: no.** _(Set to `yes` if this repo treats external PRs as feature requests; `/triage` reads this flag.)_

When set to `yes`, PRs share the issue number space and the same label and
comment endpoints under `"$API/issues/<n>"`; read a PR with
`"$API/pulls/<n>"` and its diff with `"$API/pulls/<n>.diff"`.

## When a skill says "publish to the issue tracker"

Create a Forgejo issue.

## When a skill says "fetch the relevant ticket"

Read it as in **Read an issue** above.

## Wayfinding operations

Used by `/wayfinder`. The **map** is a single issue with **child** issues as tickets.

- **Map**: a single issue labelled `wayfinder:map`, holding the Notes / Decisions-so-far / Fog body.
- **Child ticket**: an issue with `Part of #<map>` at the top of its body, listed in a task list in the map body. Labels: `wayfinder:<type>` (`research`/`prototype`/`grilling`/`task`). Once claimed, the ticket is assigned to the driving dev.
- **Blocking**: Forgejo issue dependencies. Add an edge with `curl -sf -X POST -H "$AUTH" -H 'Content-Type: application/json' -d '{"owner":"eigenshell","repo":"flextight-shenanigans","index":<blocker>}' "$API/issues/<child>/dependencies"`; read them with `curl -sf -H "$AUTH" "$API/issues/<child>/dependencies"`. Also keep a `Blocked by: #<n>, #<n>` line at the top of the child body. A ticket is unblocked when every blocker is closed.
- **Frontier query**: list the map's open children (scoped to the map's task list), drop any with an open blocker or an assignee; first in map order wins.
- **Claim**: `curl -sf -X PATCH -H "$AUTH" -H 'Content-Type: application/json' -d '{"assignees":["eigenshell"]}' "$API/issues/<n>"`, the session's first write.
- **Resolve**: comment the answer, close the issue, then append a context pointer (gist + link) to the map's Decisions-so-far.
