#!/usr/bin/env bash
# Derive the container seccomp profile for Magican Browser's namespace sandbox
# (P5-headless S4, plans/work/out/design-C2-p5-headless-shell.md §4).
#
#   make-seccomp-profile.sh <docker default.json> > magican-seccomp.json
#   docker run --security-opt seccomp=magican-seccomp.json ...
#
# Input: the default profile of the Docker engine in use
# (moby/moby profiles/seccomp/default.json at that engine's tag). The output is
# that profile with only what Chromium's namespace sandbox uses:
#   - clone(2) may also set CLONE_NEWUSER, CLONE_NEWPID and CLONE_NEWNET
#     (sandbox/linux/services/namespace_sandbox.cc: the only types it asks
#     for); CLONE_NEWNS, NEWCGROUP, NEWUTS and NEWIPC stay refused.
#   - unshare(2) is allowed with exactly CLONE_NEWUSER
#     (sandbox/linux/services/credentials.cc: its only unshare).
# setns(2) and clone3 keep their defaults. Do not also grant CAP_SYS_ADMIN:
# the profile is derived for a container without it.
#
# Fails unless the input has exactly one clone rule of the expected shape (the
# x86-64/arm64 rule that masks the namespace flags for containers without
# CAP_SYS_ADMIN), so a changed default profile is never edited blindly.
set -euo pipefail

if [[ $# -ne 1 ]]; then
  echo "usage: $0 <docker default seccomp json>" >&2
  exit 2
fi

# CLONE_NEWNS|NEWCGROUP|NEWUTS|NEWIPC|NEWUSER|NEWPID|NEWNET, moby's mask.
readonly kMobyMask=$((0x7E020000))
# CLONE_NEWUSER|NEWPID|NEWNET, the sandbox's namespaces.
readonly kSandboxNamespaces=$((0x10000000 | 0x20000000 | 0x40000000))
# Moby's mask without them: 0x0E020000. Computed, so it can't drift.
readonly kSandboxMask=$((kMobyMask & ~kSandboxNamespaces))
readonly kCloneNewUser=$((0x10000000))
if [[ $kSandboxMask -ne $((0x0E020000)) ]]; then
  echo "internal error: sandbox mask $kSandboxMask" >&2
  exit 1
fi

jq --argjson moby "$kMobyMask" --argjson sandbox "$kSandboxMask" \
   --argjson newuser "$kCloneNewUser" '
  def namespace_clone_rule:
    .names == ["clone"]
    and .action == "SCMP_ACT_ALLOW"
    and ((.args // []) | length) == 1
    and .args[0].index == 0
    and .args[0].value == $moby
    and .args[0].op == "SCMP_CMP_MASKED_EQ"
    and ((.excludes.caps // []) | index("CAP_SYS_ADMIN")) != null;
  if ([.syscalls[] | select(namespace_clone_rule)] | length) != 1 then
    error("expected exactly one namespace-masked clone rule; not editing an unknown profile")
  else . end
  | .syscalls |= map(if namespace_clone_rule then .args[0].value = $sandbox else . end)
  | .syscalls += [{
      "names": ["unshare"],
      "action": "SCMP_ACT_ALLOW",
      "args": [{"index": 0, "value": $newuser, "op": "SCMP_CMP_EQ"}],
      "excludes": {"caps": ["CAP_SYS_ADMIN"]}
    }]
' "$1"
