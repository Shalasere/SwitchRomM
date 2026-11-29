# Account/session architecture — candidate 0.3.0

This update adds RomM device registration and separates its protocol, state, persistence and rendering. It retains the 0.2.9 download fixes and host validation. The existing SDL UI remains in place; the app is not being replaced with a fork's UI framework.

## User flow

First launch opens Account, accepts a server URL and starts the device authorization flow. The Switch displays a QR, verification URL and short user code. The user approves the request in an already-authenticated RomM browser session. The app polls at the server's interval, saves the returned device-bound client token and connects to the library. No account password is needed on the Switch.

The alternate Y action accepts an eight-digit pairing code generated for a dedicated token in RomM. That protocol exchanges a code for a new token secret; it is distinct from device-initiated approval. Both methods request/require read access to platforms and ROMs. The device-initiated token's device ID is preserved as a foundation for future device services, without adding save sync or install actions now.

Protocol sources: [device-auth endpoints](https://github.com/rommapp/romm/blob/master/backend/endpoints/device/auth.py), [request/response schemas](https://github.com/rommapp/romm/blob/master/backend/endpoints/responses/device/auth.py), [client-token endpoints](https://github.com/rommapp/romm/blob/master/backend/endpoints/client_tokens.py), and [official token documentation](https://docs.romm.app/latest/developers/client-api-tokens/). The endpoint names/schemas were also checked against this user's running RomM 5.4.1 OpenAPI specification.

## Boundaries

`device_credential.hpp` and `account_model.hpp` keep domain/presentation data independent of transport, workers and SDL. `server_url.hpp/.cpp` provides shared URL validation for the protocol and store.

```mermaid
flowchart TD
  App[Application / main thread] --> Account[AccountController]
  Account --> Worker[Owned async worker]
  Worker --> Pairing[Typed pairing protocol]
  Pairing --> HTTP[Shared HTTP transport]
  HTTP --> RomM[RomM server]
  Account --> Store[Recoverable account store]
  App --> Session[SessionConfig value snapshots]
  Session --> Jobs[Platform / ROM / search / diagnostics jobs]
  App --> View[AccountSnapshot]
  View --> Screen[SDL account screen + QR]
```

- `pairing.hpp/.cpp`: maps typed Begin/Poll/Exchange requests to JSON POSTs and validates responses. HTTP transport is injectable. It does not know about SDL, app views or files. Polling distinguishes pending, slow-down, transient failure, denial and expiry. Errors never include raw response bodies, access tokens or secret device codes.
- `account.hpp/.cpp`: the main-thread controller owns one asynchronous worker, flow generation, cancellation flag, monotonic polling schedule and credential handoff. Cancelled/older results cannot save a token or activate a session. Secret device codes and access tokens are private; `AccountSnapshot` contains presentation data only. A returned token is retained privately if persistence fails, allowing a save retry without repeating a single-use exchange.
- `account_store.hpp/.cpp`: versioned, server-bound account record with a random installation identifier. Writes flush/close an exclusive sibling temporary file, move the previous record to `.bak`, then rename the staged file into place. This avoids relying on overwrite-rename behavior in Horizon/libnx. Startup completes a valid staged commit or restores the backup after interruption. A failed write preserves the previous record. Tokens remain ordinary files on the Switch SD; FAT32 does not provide host-style file permissions. The current store is one active profile.
- `session.hpp`: mutex-protected configuration holder. Jobs receive value snapshots on submission. Authentication changes cannot alter an in-flight job's identity, server or settings. Generations independently prevent obsolete results from changing UI state.
- `account_screen.hpp/.cpp`: SDL rendering from the token-free snapshot, using the existing text painter. QR encoding uses the MIT-licensed [Nayuki QR generator](https://github.com/nayuki/QR-Code-generator), with its license retained in the vendored C source/header. QR content is the verification URL with the public user code, never the secret polling code or access token.
- `api.hpp/.cpp`: API declarations depend on models rather than the entire application `Status`. `fetchPlatformList` returns data; the old `fetchPlatforms(Status&)` function remains a compatibility adapter. Removed the process-global platform digest cache, which was not keyed by server/session.
- `http_common.hpp/.cpp`: explicit request payload support, with payload/method state reset for curl handle reuse. Both pairing methods use this shared transport, including its TLS verification, response-size bound, cancellation and redirect policy.
- `main.cpp`: composes the modules, applies successful credential handoffs, owns UI transitions and starts asynchronous platform loading. It no longer performs the initial platform fetch synchronously. Library/search caches are cleared after account changes. Downloads must be idle before opening Account; pending work blocks server changes.

Account and platform workers shut down before the HTTP stack. Existing cover/download jobs retain their own copied configurations. `.env`/JSON compatibility remains, including anonymous access to explicitly configured public servers; a persisted sign-out suppresses automatic fallback to legacy credentials.

## State and failure behavior

Idle → Starting → Waiting → SignedIn. Token-code exchange uses Exchanging instead of Starting/Waiting. Denied, Expired and Error are terminal until the user retries. Polling respects server interval and slow-down; network/5xx failures retry within the local expiry deadline. Starting/exchanging is not retried automatically because the server may already have consumed a one-time code.

The token is saved before the main thread receives a credential event. A successful event replaces the active session, clears cached remote library data, and submits a platform fetch. Invalid or revoked credentials return to Account. Local sign-out does not claim to revoke a server token; revocation stays in the RomM web UI so the client does not request account-management write scopes.

Server selection made in the app is persisted explicitly. A saved token never silently attaches to a different configured server. Manual tokens/Basic credentials remain fallbacks when no applicable pairing record exists, except after explicit local sign-out.

## Validation and limits

At the time of the 0.3.0 candidate, the host unit tests, the download integration scenarios and the localhost pairing integration all passed (current totals: see `docs/UPDATE-2026-11.md`). The pinned devkitPro build produced a 0.3.0 NRO. `git diff --check` passed.

Host unit coverage includes payloads/scopes, malformed responses, verification URLs, pending/slow-down/denial/expiry, rate limiting, short-code normalization, credential transaction failure, save retry, server binding/selection, local sign-out, late-result cancellation and configuration snapshots. A separate localhost integration runs the production JSON POST transport/controller, consumes a synthetic approval, uses its bearer token against the platform API and restores the saved login. The existing ten real-HTTP download scenarios remain regression checks.

The real RomM 5.4.1 server accepted device initialization and pending polls through the production client. The test was cancelled without approval, so no device-bound token was issued. Full real-server approval/token issuance, Switch QR scanning, keyboard/controller flow, SD persistence and Switch-side TLS still require interactive/device validation. The earlier live Basic-auth download checks are documented in `UPDATE-2026-11.md`.

GitHub Actions defines host unit, download integration, pairing integration and pinned devkitPro NRO build checks. It has not been run remotely for this local branch.

## Remaining architectural work

The legacy library/search/download orchestration and much of the SDL renderer remain in `main.cpp`; future changes can move them into controllers/presentation modules using the account boundary as the model. Save sync, firmware management, install reporting, multi-profile accounts, automatic server-token revocation and the forks' theme/carousel systems remain separate features. They are not prerequisites for browser-based pairing.
