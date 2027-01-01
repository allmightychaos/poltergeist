# Writing a Poltergeist add-on

Poltergeist is a small Windows host that Home Assistant (HA) calls over HTTP. It does nothing by itself. Every function is an add-on.

## What an add-on is

A folder with a manifest (`addon.json`) and one exe, written in any language. It is shipped as a zip file.

Poltergeist starts the exe once per call with one argument, passes values in environment variables and reads the answer from the first line of stdout. There is no library to link and nothing stays resident.

## Quick start

Copy [`addon-template/`](addon-template). It has one action with an argument and a setting, and one status value shown as a sensor. Building it needs Visual Studio 2022 with C++.

```powershell
.\build-addon.ps1
```

The result is `%USERPROFILE%\poltergeist-build\addons\example.zip`. To rename it, change `$name` in `build-addon.ps1` (it names the folder and the zip), the file name in `native\` and `"exe"` in `addon.json`.

You can run the exe without Poltergeist:

```powershell
$env:SET_GREETING = "Hi"
$env:ARG_NAME = "Ann"
& "$env:USERPROFILE\poltergeist-build\addons\example\example.exe" greet
```

```
200 {"status": "ok", "message": "Hi, Ann!"}
```

## Folder, zip and names

```
example.zip
└── example\
    ├── addon.json
    └── example.exe
```

**Folder name** = add-on name, used in URLs. 1 to 32 characters from `a-z 0-9 _ -`. An add-on in a folder with any other name (including upper case) is not loaded, and the log says why. Folders starting with a dot are ignored.

**Reserved names:**

| Name | Why |
|---|---|
| `unlock`, `power`, `powerplan`, `gw2` | Official add-ons. A Poltergeist update replaces any installed add-on of these names with the official one. |
| `update` | `POST /update/install` belongs to Poltergeist, so an action `install` of such an add-on cannot be called. |

**Action names** are manifest keys, 1 to 32 characters from `a-z 0-9 _ -`: the name goes into the URL and is put unquoted on the command line. `setup` and `status` are reserved: those arguments are used by [setup](#setup-menu-item) and [status_command](#status-and-status_command). An add-on that declares such an action is skipped.

**The exe** is a file name inside the add-on folder, without any path (`\ / : "` are not allowed).

**Zip:** put exactly one folder into it. Poltergeist installs every top-level folder that contains `addon.json` and ignores everything else in the zip. A zip without such a folder is renamed to `<name>.zip.ungueltig`.

An installed folder of the same name is replaced as a whole, so do not keep data in your add-on folder. Third-party add-ons are not updated automatically.

## How the exe is called

```
"C:\Program Files\Poltergeist\addons\example\example.exe" greet
```

- One argument: the action name, `status` or `setup`.
- Working directory: the add-on folder.
- No console window. There is no input on stdin.
- The exe can be started several times in parallel. Only `run_as: user` actions are limited to one instance per action.

### Variables

| Variable | Source |
|---|---|
| `SET_<NAME>` | Every value in this add-on's settings: the keys of `defaults` (as changed by the user) and `SET_ENABLED`. |
| `ARG_<NAME>` | Every field of the JSON request body, whether you expect it or not. Actions only. |
| `SET_LOG_FILE` | Full path of the log file for add-ons. |

Rules for both:

- A name is used only if it has 1 to 32 characters from `A-Z a-z 0-9 _`. It is upper-cased.
- Strings are passed unchanged, including line breaks. Numbers are passed as written. Booleans become `true` or `false`.
- `null`, arrays, objects and strings containing NUL are left out.
- An empty string gives a variable that exists and is empty.
- Values are UTF-16 in the Windows environment. In C or C++ read them with `GetEnvironmentVariableW`, and handle a value longer than your buffer.

The request body is empty or a JSON object in UTF-8 of at most 4096 bytes. Anything else is answered with `400 {"error": "bad_request"}` and your exe is not started. Numbers must follow the JSON grammar (`7`, not `007`); that goes for `addon.json` and your answers, too.

An add-on never receives the token or the secret. With `auth: challenge` the body field `response` arrives as `ARG_RESPONSE`, like any other field.

Do not use `log_file` as a setting name (it collides with `SET_LOG_FILE`), nor `enabled` or `todo`.

Defaults are copied into the configuration when a key is first seen. Changing a default in a new version of your add-on does not change existing installations.

## The answer

For `run_as: system` actions and for `status`, the first line of output is the answer:

```
<HTTP code> <JSON object>
```

```
202 {"status": "started"}
```

- The code must be from 200 to 599, followed by a space. The body must be a JSON object in UTF-8 on the same line, without a byte order mark. Keep the line well below 64 KB.
- **stdout and stderr are the same pipe.** Print nothing before the answer, not even warnings to stderr.
- Invalid output, no output or an exe that cannot be started gives `500 {"error": "addon_failed"}`.
- Time limit for the first line: **10 s** for actions, **5 s** for `status`. After that the process is killed and the answer is `500 {"error": "addon_failed"}`.
- The HA integration waits 10 s in total for a request. It runs into that for an action that takes the full 10 s, and `GET /status` runs all `status` calls one after the other: a few hanging ones make the PC appear unreachable. Stay well below both limits.
- The program may go on working after the first line. There is no time limit then, except that a Poltergeist update ends the processes of the add-ons it replaces. **Flush stdout** after the first line, because output to a pipe is buffered.
- Later lines are written to the Poltergeist log, prefixed with `[<name>]`.
- The exit code is ignored. Only the first line counts.

HA treats 200 and 202 as success and every other code as an error. A body with `"status": "busy"` is shown as "already running". Use 400 for bad arguments and 500 for failures. Avoid 403, 404, 409 and 429, which Poltergeist uses itself.

## run_as: system or user

Set per action.

| | `system` (default) | `user` |
|---|---|---|
| Runs as | `SYSTEM`, in session 0, without access to the user's desktop | The user at the console, not elevated, on the desktop |
| HTTP answer | Your first output line | Always `202 {"status": "started"}` at once, or `200 {"status": "busy"}` while the same action still runs |
| Output | Read as described above | Discarded. Write your log to `SET_LOG_FILE`. |
| Exit code | Ignored | Logged. HA never sees it. |
| Time limit | 10 s for the answer | Killed after 15 minutes |

If nobody is logged on at the console, a `user` action still answers 202 and only the log shows the failure.

`status` always runs as `SYSTEM`.

Only the exact values `system` and `user` are allowed. Anything else makes Poltergeist [skip the add-on](#addonjson).

## addon.json

UTF-8 JSON, with or without a byte order mark. Poltergeist skips the whole add-on and logs the reason (once, and again when the reason changes) if:

- the file is not a valid JSON object, or `exe` is missing or contains a path,
- `actions` or one of the actions is not an object, or an action name breaks the [naming rule](#folder-zip-and-names) or is reserved,
- `run_as`, `auth`, `rate_limit` or `hidden` of an action has a value not listed [below](#actions).

Use the exact value types below: elsewhere a wrong type is not reported, the field just falls back to its default. Unknown fields are ignored.

### Top level

| Field | Type | Default | Meaning |
|---|---|---|---|
| `exe` | string | required | File name of the program. Without it the add-on is skipped. |
| `title` | string | folder name | Display name. |
| `title_en` | string | `title` | English display name, see [Languages](#languages). |
| `defaults` | object | `{}` | Settings and their default values. `defaults.enabled` (bool, default `true`) sets whether a new add-on is on. |
| `actions` | object | `{}` | Action name → [action](#actions). Only declared actions can be called. |
| `status` | object | `{}` | Field name → [process check](#status-and-status_command). |
| `status_command` | bool | `false` | Call `<exe> status` for more status fields. |
| `sensors` | object | `{}` | Status field → [sensor](#sensors) in HA. |
| `selects` | array | `[]` | [Drop-down lists](#selects) in HA. |
| `settings` | array | `[]` | [Fields in the settings window](#settings). |
| `setup` | string | none | Label of a [setup menu item](#setup-menu-item) in the tray. |
| `setup_en` | string | `setup` | English label. |
| `setup_again` | string | `setup` | Label once the add-on is set up. Needs `setup_file`. |
| `setup_again_en` | string | `setup_again` | English label. |
| `setup_file` | string | none | Key in `defaults` that holds a file path. The add-on counts as set up when that file exists. |
| `setup_done` | string | "Already set up." | Text shown before running setup again. |
| `setup_done_en` | string | `setup_done` | English text. |

### actions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `title` | string | action name | Button name in HA. |
| `title_en` | string | `title` | English name. |
| `icon` | string | none | Material Design icon, for example `mdi:power`. |
| `auth` | string | `token` | `token`: the token is enough. `challenge`: the caller must also answer a [challenge](#http-api). |
| `run_as` | string | `system` | `system` or `user`. |
| `rate_limit` | integer | `0` | Minimum seconds between two calls, 0 = none. Digits only. Calls with a wrong challenge answer count too, calls with a wrong token do not. |
| `hidden` | bool | `false` | Not offered in HA, but still callable. |

HA buttons send no arguments. Give every argument of a button action a default, or set `hidden`.

### status and status_command

`status` reports whether a program is running:

```json
"status": {"running": {"process": "notepad.exe"}}
```

| Field | Type | Default | Meaning |
|---|---|---|---|
| `process` | string | none | Exe file name, without path, case does not matter. The status field is `true` while it runs. |

With `"status_command": true`, `<exe> status` is run too and the fields of its JSON object are added to the status:

```
200 {"on_battery": false}
```

- It gets `SET_` variables, no `ARG_`.
- It runs on every `GET /status` (HA asks about once a minute), one add-on after the other. Make it fast.
- It is not run while the add-on is off.
- Always answer 200. The fields of an error answer show up in the status too.
- `enabled` is set by Poltergeist and cannot be overwritten. Do not use the names from `status` as field names: you would overwrite them.

### sensors

Each key is a status field with a boolean value. It appears in HA as a binary sensor. Other value types show as unknown.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `title` | string | field name | Sensor name. |
| `title_en` | string | `title` | English name. |
| `icon` | string | none | `mdi:` icon. |

### selects

A drop-down list in HA, filled from the status. Choosing an entry calls `action` with the body `{"<arg>": "<id>"}`. That action is then not shown as a button.

```json
"selects": [{"title": "Plan", "action": "set", "arg": "plan", "options": "plans", "value": "active"}]
```

```
200 {"plans": [{"id": "high", "name": "High performance"}], "active": "high"}
```

| Field | Type | Default | Meaning |
|---|---|---|---|
| `action` | string | required | Action to call. |
| `arg` | string | required | Body field for the chosen id. Your exe reads `ARG_<ARG>`. |
| `options` | string | required | Status field with the list `[{"id": string, "name": string}]`. |
| `value` | string | required | Status field with the active id. |
| `title` | string | `<action>_<arg>` | Name in HA. |
| `title_en` | string | `title` | English name. |
| `icon` | string | none | `mdi:` icon. |

An entry without one of the four required fields is left out. Entries of the list without a string `id` and a string `name` are ignored by HA.

### settings

What the user can change in the settings window. Every add-on has an on/off switch there, without any entry.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `key` | string | required | Must be a key of `defaults`. |
| `label` | string | `key` | Text of the field. |
| `label_en` | string | `label` | English text. |
| `type` | string | none | Only `"file"`: adds a "Browse…" button. |
| `min`, `max` | number | none | Limits for numbers. |

The kind of field follows the default value: boolean, number or string. A default written with a decimal point (`0.8`) allows decimals, otherwise whole numbers only. Keys with an array, object or `null` default are not shown. At most 40 fields are shown.

**Every user of the PC can read these values.** Never list a password, PIN or key here.

### setup menu item

With `setup`, the tray menu offers an entry that runs `<exe> setup`:

- It runs **with administrator rights** in the user's session, not as `SYSTEM`. The account may differ from the logged-on user.
- It gets `SET_` variables. There is no time limit and its output is not read.
- The program shows its own window.
- Exit code 0: Poltergeist turns the add-on on. 1: cancelled. Anything else: "Couldn't be set up".
- Not reachable over the network (unless you declare an action named `setup`, see above).

With `setup_file`, the add-on cannot be switched on in the settings window until that file exists.

```json
"setup": "Set PIN…",
"setup_again": "Change PIN…",
"setup_file": "pin_file",
"defaults": {"enabled": false, "pin_file": "C:\\ProgramData\\Poltergeist\\example.pin"}
```

Environment variables in the path are not expanded.

## Languages

`title`, `label`, `setup`, `setup_again` and `setup_done` are shown everywhere, unless a variant ending in `_en` exists:

- On the PC, Windows in German shows the plain field. Any other display language shows `_en` if present.
- HA in German shows `title`. Any other language shows `title_en` if present.

So an English-only add-on just uses `title` and no `_en` fields. A German add-on adds `_en` for everyone else. Log lines and HTTP answers are not translated. Windows your exe opens itself are your job.

## Installing and testing

Install: tray icon → "Add add-on…" and choose the zip, or copy the zip into `C:\Program Files\Poltergeist\addons` (needs administrator rights). No restart is needed.

Copy the token from the tray menu ("For YAML" → "Copy token"). Then, in PowerShell on the PC:

```powershell
$h = @{ "X-Token" = "<token>" }
Invoke-RestMethod http://localhost:8766/status -Headers $h | ConvertTo-Json -Depth 5

Invoke-RestMethod http://localhost:8766/example/greet -Method Post -Headers $h -ContentType "application/json; charset=utf-8" -Body '{"name": "Ann"}'
```

Or with curl:

```powershell
curl.exe -H "X-Token: <token>" http://localhost:8766/status
curl.exe -X POST -H "X-Token: <token>" http://localhost:8766/example/greet
```

Problems show up in `C:\ProgramData\Poltergeist\poltergeist.log` (administrators only). Add-ons in the user session log to `C:\ProgramData\Poltergeist\logs\child.log`.

## HTTP API

Port 8766, plain HTTP. Every request needs the header `X-Token`. The firewall rule admits only the HA address from the network.

| Endpoint | Answer |
|---|---|
| `GET /status` | `{"addons": {"<name>": {"enabled": true, …}}, "busy": ["<name>/<action>"], "info": "…", "push": "…", "update": {…}}`. `plugins` is a copy of `addons` for older clients. `busy` lists the `run_as: user` actions that are still running. `info` changes when the add-on descriptions or the Poltergeist version change. |
| `GET /info` | `{"id", "name", "version", "mac": […], "addons": […], "update": {…}}`, see [below](#info-and-webhook). Starts no add-on. |
| `GET /challenge` | `{"nonce": "…"}`, valid once, for 30 s. A new one replaces the old one. |
| `POST /<add-on>/<action>` | The add-on's answer, see above. |
| `POST /unlock` | Short form of `POST /unlock/unlock`. |
| `POST /subscribe` | Body `{"webhook_id": "<64 hex, a-f>", "port": <port>}`: report changes to this [webhook](#info-and-webhook) at the caller's address. `200 {"status": "subscribed"}` or `400 {"error": "bad_request"}`. |
| `POST /update/install` | `202 {"status": "started"}`, `404 no_update`, `409 busy`, `429 rate_limited`. |

For an action with `auth: challenge`, get a nonce and send `{"response": "<hex>"}` in the body, where `<hex>` is the lower-case SHA-256 of secret followed by nonce.

Errors from Poltergeist, as `{"error": "…"}`:

| Code | `error` |
|---|---|
| 400 | `bad_request` (body is not a JSON object, see [variables](#variables)) |
| 403 | `forbidden` (wrong token), `disabled` (add-on is off), `bad_response` (wrong or expired challenge answer) |
| 404 | `not found` |
| 409 | `updating` |
| 429 | `rate_limited` |
| 500 | `addon_failed` |

### /info and webhook

Each entry of `addons` in `/info`. Fields marked `?` are left out when there is nothing to say.

| Field | Contents |
|---|---|
| `name`, `title`, `title_en?`, `enabled` | The add-on. |
| `actions` | `[{"name", "title", "title_en?", "icon?", "auth?"}]`, without hidden actions. `auth` is only present as `"challenge"`. |
| `sensors?` | `[{"key", "title", "title_en?", "icon?"}]` |
| `selects?` | `[{"title?", "title_en?", "icon?", "action", "arg", "options", "value", "auth?"}]`. `auth` is only present as `"challenge"` when the action is hidden. |

`update` in `/info` and `/status`:

| Field | Contents |
|---|---|
| `installed`, `latest` | Version strings. |
| `available` | `true` if a newer version can be installed. |
| `notes_url` | Release notes, `""` unless `available`. |
| `checked` | Unix time of the last check, `0` = never. |
| `error` | `""`, or why the last check failed. |
| `state` | `"idle"` or `"installing"`. |
| `result?` | Last installation: `{"version", "state": "ok" \| "failed" \| "rolled_back", "message", "time"}`. |

After `POST /subscribe`, Poltergeist sends `POST http://<caller>:<port>/api/webhook/<webhook_id>` with the body `{"event": "changed" | "suspend" | "shutdown"}`. `changed` means: ask `/status` again.

## Security

- A `system` add-on and every `setup` program have **full control of the PC**. Install add-ons only from sources you trust. Poltergeist does not verify third-party add-ons.
- **Validate every `ARG_` value.** It comes from the network. Check length and characters, prefer a fixed list of allowed values, and never build a command line or path from it unchecked.
- **Never put secrets in `settings`**: every user of the PC can read them. Do not print secrets either, output goes to the log. If you need one, ask for it in `setup` and store it protected (for example with DPAPI, in a file only `SYSTEM` and administrators can read).
- **The traffic is plain HTTP.** Anyone who can read your network sees the token and all bodies. Use `auth: challenge` for actions that must not be triggered with a sniffed token. The challenge answer proves knowledge of the secret, but it does not cover the path or the body.

## Stability promise

From Poltergeist 1.0 on, 1.x releases only **add optional fields**. What stays:

- the names and meanings of the fields in `addon.json`,
- the calling convention: arguments, `SET_` variables, `ARG_` variables and the answer on stdout,
- the HTTP endpoints.

Unknown fields are ignored, so an add-on or client can be written to work with older and newer 1.x versions. A breaking change means 2.0.

**Not covered** by the promise:

- files under `C:\ProgramData\Poltergeist` (layout of `config.json`, `public\*.json`),
- command line options of `Poltergeist.exe`,
- log texts.
