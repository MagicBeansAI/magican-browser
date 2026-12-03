#!/usr/bin/env bash
# Derive the container seccomp profile for Magican Browser's namespace sandbox
# and Magician's bubblewrap boxes (P5-headless S4,
# plans/work/out/design-C2-p5-headless-shell.md §4).
#
#   make-seccomp-profile.sh <docker default.json> > magican-seccomp.json
#   docker run --security-opt seccomp=magican-seccomp.json ...
#
# Input: the default profile of the Docker engine in use
# (moby/moby profiles/seccomp/default.json at that engine's tag). Both
# sandboxes run unprivileged, on user namespaces, in a container without
# CAP_SYS_ADMIN, so the output adds exactly what they call:
#   - clone(2) and unshare(2) with namespace flags. Chromium asks for user,
#     PID and network namespaces (sandbox/linux/services/namespace_sandbox.cc,
#     credentials.cc); non-setuid bubblewrap also makes mount, IPC, UTS and
#     cgroup namespaces (Magician's boxes use --unshare-all). Restricting
#     unshare further would add nothing once clone may take every flag.
#   - mount(2), umount2(2) and pivot_root(2), which bubblewrap uses to build
#     a box. The kernel still requires CAP_SYS_ADMIN in the user namespace
#     owning the mount namespace, so they work only inside a namespace the
#     caller made itself.
# setns(2) and clone3 keep the engine's defaults (refused, and ENOSYS so
# glibc falls back to clone). Do not also grant CAP_SYS_ADMIN: the profile
# is derived for a container without it, and bubblewrap must not be setuid
# (Dockerfile MAGICIAN_BWRAP_SETUID=0; README "Sandbox").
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

jq --argjson moby "$kMobyMask" '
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
  # The namespace flags are no longer masked on clone (the rule keeps its
  # excludes, so it still applies only without CAP_SYS_ADMIN).
  | .syscalls |= map(if namespace_clone_rule then del(.args) else . end)
  | .syscalls += [{
      "names": ["unshare", "mount", "umount2", "pivot_root"],
      "action": "SCMP_ACT_ALLOW",
      "excludes": {"caps": ["CAP_SYS_ADMIN"]}
    }]
' "$1"
