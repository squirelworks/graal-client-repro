# q1 handshake reconciliation — pending evidence

The ordinary handshake is active and default. The requested q1-only
alternate is labeled exactly `stupid-idiot handshake`; no alternate wire
fields have been selected and the implementation is not complete yet.

## Current source, pinned at the fork baseline

Baseline: `8ef7ab1090974cf0abb247e9fb17bd0fbbbf4961`.
`common/cpp/graal3dengine/src/link.cpp` writes the challenge with the chosen
connect sequence. The connect request repeats that sequence and the returned
digest, then writes the connection-class fields, protocol current/minimum,
password and connection arguments. The ordinary argument count is two;
when the existing Seihai hello extension is enabled it is three, with the
hello appended. The 6037 host enables that extension by default and already
provides `--no-seihai3d` to disable it. The host derives a sequence from its
clock unless a test explicitly fixes it.

These are source observations, not proof that either field explains a
Sharp3D failure. No credential or real endpoint is included here.

## Inputs required before alternate implementation

- [ ] Exact sequence/extra-argument hypothesis, with its target build.
- [ ] The capture owner's sanitized decoded capture and identity/context, distinguishing
  observed fields from inferred server expectations.
- [ ] A field-by-field reconciliation against current source and the
  existing `--no-seihai3d` behavior.
- [ ] Independently authored expected-byte cases for the selected alternate,
  keeping ordinary output unchanged and the alternate disabled by default.

Do not claim Sharp3D compatibility from a synthetic fixture or copied lab
notes. Keep alternate changes inside q1; ordinary 6037, other Frankenstein
series and the shared normal 5.12 implementation stay unchanged.

## Hypotheses now identified, capture still required

The reported sequence hypothesis is that a peer response might use the
recorded sequence `0x400` rather than the current clock-derived sequence.
Current source explicitly ignores a differing OOB sequence. This makes the
hypothesis testable, but does not establish what Sharp3D actually returned.
The extra-argument hypothesis is separate: the existing Seihai hello adds a
third argument, and `--no-seihai3d` already gives the ordinary two.

Synthetic q1 tests now exercise `0x400` and an independently chosen sequence,
reject mismatched responses, accept matching ones, and decode both hello
argument counts. They establish current source behavior, not server behavior.
The inherited renderer is a software/OpenGL world renderer, not merely a
stand-in screen; any live success report must identify the actual frame.

Before a live test, confirm the active VM owner, configured route and
ordinary login/join authorization. A Seihai gserver test remains distinct
from third-party Sharp3D. No live endpoint or credential is committed here.
