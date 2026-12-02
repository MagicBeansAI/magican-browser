#!/usr/bin/env bash
# Derive the container seccomp profile for Magican Browser's namespace sandbox
# (P5-headless S4, plans/work/out/design-C2-p5-headless-shell.md §4).
#
#   make-seccomp-profile.sh <docker default.json> > magican-seccomp.json
#   docker run --security-opt seccomp=magican-seccomp.json ...
#
# Input: the default profile of the Docker engine in use
# (moby/moby profiles/seccomp/default.json at that engine's tag). The output is
# that profile with exactly one relaxation: the namespace flags of clone(2),
# plus unshare(2) and setns(2), are allowed without CAP_SYS_ADMIN, so
# Chromium's user-namespace sandbox can start. Nothing else changes; clone3
# stays ENOSYS (glibc falls back to clone). Do not also grant CAP_SYS_ADMIN:
# the profile is derived for a container without it.
#
# Starting from the engine's own profile, rather than a hand-kept copy, keeps
# every other default restriction current with the engine.
set -euo pipefail

if [[ $# -ne 1 ]]; then
  echo "usage: $0 <docker default seccomp json>" >&2
  exit 2
fi

jq '
  # The clone rule that applies without CAP_SYS_ADMIN masks out the namespace
  # flags. Drop that mask (and the exclusion that scopes it) so clone with
  # CLONE_NEWUSER and friends is allowed.
  .syscalls |= map(
    if ((.names | index("clone")) != null)
       and ((.args // []) | length) > 0
       and ((.excludes.caps // []) | index("CAP_SYS_ADMIN")) != null
    then del(.args) | .excludes |= (del(.caps) | if . == {} then null else . end)
         | if .excludes == null then del(.excludes) else . end
    else . end
  )
  # unshare and setns are otherwise allowed only with CAP_SYS_ADMIN.
  | .syscalls += [{"names": ["unshare", "setns"], "action": "SCMP_ACT_ALLOW"}]
' "$1"
