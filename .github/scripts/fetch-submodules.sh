#!/usr/bin/env bash
# CI step: fetches the submodules of the checkout in the current directory, as `submodules: true`
# of actions/checkout does, and tries again after a pause.
#
# actions/checkout runs `git submodule update` only once, so one request to github.com that timed
# out failed the job. git itself clones a submodule again after a failed clone, but it stops at a
# failed fetch of the pinned commit.
#
# Each try has no time limit of its own. In the failed jobs, the connection that did not open ended
# after 5 minutes (the connect timeout of curl), git then failed, and a new try can start. The
# timeout-minutes of the step limits all the tries together.
set -euo pipefail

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
