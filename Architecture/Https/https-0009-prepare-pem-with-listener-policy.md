# HTTPS-0009: Prepare PEM with the listener policy

Use the backend selected in HttpsServerOptions for both preparation and
startup. Reject an explicitly different provisioning backend before any
lookup. Leave key naming, persistence policy and journal binding explicit.
The helper only calls ordinary read-only provisioning and setIdentity.

Keep the nonmovable credentials with the application, not in every staged
options copy or connection slot. A prepared snapshot borrows credentials
and PEM storage. Discard all snapshots after drain before reusing that
storage. To stage a replacement while serving, use a second owner.
