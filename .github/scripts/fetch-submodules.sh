#!/usr/bin/env bash
# CI step: fetches the submodules of the checkout in the current directory with the command and the
# credentials of `submodules: true` of actions/checkout, and tries again after a pause.
#
# actions/checkout runs `git submodule update` only once, so one request to github.com that timed
# out failed the job. git itself clones a submodule again after a failed clone, but it stops at a
# failed fetch of the pinned commit.
#
# Each try has no time limit of its own. In the failed jobs, the connection that did not open ended
# after 5 minutes (the connect timeout of curl), git then failed, and a new try can start. The
# timeout-minutes of the step limits all the tries together.
#
# Environment:
#   GITHUB_TOKEN    the token of the job (optional). GitHub limits clones with no credentials more.
#   GITHUB_ACTIONS  the script sends the token only when this is `true`: only the Actions runner
#                   hides it in the log.
set -euo pipefail

# As actions/checkout does, git sends the token in a header. The header is in the environment of
# git, so no config file gets it.
if [[ ${GITHUB_ACTIONS:-} == true && -n ${GITHUB_TOKEN:-} ]]; then
    basic=$(printf 'x-access-token:%s' "$GITHUB_TOKEN" | base64 | tr -d '\n')
    echo "::add-mask::$basic"
    count=${GIT_CONFIG_COUNT:-0}
    export "GIT_CONFIG_KEY_$count=http.https://github.com/.extraheader"
    export "GIT_CONFIG_VALUE_$count=AUTHORIZATION: basic $basic"
    export GIT_CONFIG_COUNT=$((count + 1))
fi
# A request that asks for a password fails at once, as in actions/checkout.
export GIT_TERMINAL_PROMPT=0 GCM_INTERACTIVE=Never

attempts=3
for attempt in $(seq "$attempts"); do
    # The command of actions/checkout, with its default fetch-depth of 1.
    if git -c protocol.version=2 submodule update --init --force --depth=1; then
        exit 0
    fi
    if (( attempt == attempts )); then
        echo "::error::git submodule update failed $attempts times"
        exit 1
    fi
    echo "::warning::git submodule update failed (attempt $attempt of $attempts), trying again in 30 seconds"
    sleep 30
done
