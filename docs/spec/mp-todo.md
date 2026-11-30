# Multiplayer TODO(spec) markers

There is no separate index. Every `TODO(spec)` marker in the multiplayer specs and code marks a behaviour that is not
proven from the original (an address not read, a default not checked, an exact text or coding unknown), and the port's
own choice is stated at the marker. The markers themselves are the index: list the open ones with

    grep -rn "TODO(spec)" docs src apps

An earlier hand-kept list went out of date (its line citations shifted and resolved items stayed in it), so it was
removed. When a point is resolved, remove or narrow the marker at its source. The convention itself
(docs/spec/net.md section 1) is not an entry.
