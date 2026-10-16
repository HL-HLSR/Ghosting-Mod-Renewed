# Historical server — do not deploy

`index.js` is retained as an old protocol example. It is not the maintained
dedicated server and is unsafe to expose to untrusted clients: truncated
datagrams can escape the message callback as exceptions, and update/disconnect
messages do not check the sender against the user's session endpoint.

Use the maintained `ghserver` distribution (`index.js` plus `src/`, package
version 1.1.0 at the time of this audit). Its hardening still does not provide
cryptographic peer authentication; see its README for the remaining UDP
spoofing/return-routability limitations.

The historical implementation is intentionally unchanged here.
