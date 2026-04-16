# Security considerations

## Current model

The current project uses **application-level authentication**, not BLE transport-level security.

That means:

- the board advertises openly over BLE
- nearby clients can discover and connect to it
- typing is blocked until `AUTH <password>` succeeds

Default password in this repository:

```text
123456
```

This default is intentionally simple for demonstration and should be changed before any sensitive use.

## Threat model

### A nearby attacker can:

- discover the BLE peripheral
- attempt to connect
- try to guess the application password
- observe advertisement metadata such as the device name

### A nearby attacker cannot (without authentication):

- trigger typing successfully
- modify pacing successfully if command authentication remains enforced before use

## Important limitations

### No BLE pairing / bonding by default

This means there is:

- no OS-level passkey prompt
- no bonded-device trust store
- no BLE transport encryption requirement enforced by the firmware

### No cryptographic message authentication

The command protocol is plain text.

A client that knows the password can:

- authenticate
- change pacing
- send text

## Recommended hardening steps

If you plan to use this outside a lab or personal setup, consider:

### 1. Change the default password

At minimum, replace `123456` in the firmware and sender scripts.

### 2. Enable BLE pairing / bonding

Possible improvements:

- passkey pairing
- MITM protection
- bonded devices only

### 3. Restrict connections

Possible approaches:

- allow only one central at a time
- stop advertising after trusted connection
- add MAC/address allow-list logic (with the usual BLE privacy caveats)

### 4. Add idle timeout

Examples:

- deauthorize after N seconds of inactivity
- require re-authentication after disconnect

### 5. Rotate or externalize secrets

Instead of hardcoding the password:

- store it in configuration flash
- allow changing it over a protected setup flow

## Operational safety

Because the target machine sees a normal USB keyboard, be careful with:

- where the cursor focus is
- auto-indent / auto-format features in editors
- privileged terminals or shells

The bridge will type into whichever window currently has focus.

## Public repository note

If you publish a project like this publicly, document clearly that:

- this is a lab / automation tool
- users are responsible for obeying policy and law
- stronger authentication should be added before production use
