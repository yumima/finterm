#!/usr/bin/env bash
# run-results.sh — one screen for a run of the release workflow: every check of
# every job (passed, failed, how long), what failed and why (the job's
# annotations), and the installers it has ready to download.
#
#   .github/ci/run-results.sh            the latest run of the current branch's CI
#   .github/ci/run-results.sh <run id>   that run
#   .github/ci/run-results.sh <branch>   the latest run on that branch
#
# The workflow's last job runs this same script into the run's summary page, so
# what CI shows and what you get here are one thing. Needs gh (signed in) and jq.
set -euo pipefail
repo="${GITHUB_REPOSITORY:-hanlexon/finterm}"
arg="${1:-}"
if [[ "${arg}" =~ ^[0-9]+$ ]]; then
    run="${arg}"
else
    branch="${arg:-$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo main)}"
    run="$(gh api "repos/${repo}/actions/workflows/release.yml/runs?branch=${branch}&per_page=1" --jq '.workflow_runs[0].id // empty')"
    [ -n "${run}" ] || { echo "no run of the release workflow on ${branch}" >&2; exit 1; }
fi

# (Without this script's own job, "Results": it is running while it reports.)
jobs="$(gh api --paginate "repos/${repo}/actions/runs/${run}/jobs?per_page=100" --jq '.jobs[]' |
        jq -s '[.[] | select(.name | test("^Results") | not)]')"
verdict="$(jq -r '
    ([.[] | select(.conclusion == "failure")] | length) as $failed |
    ([.[] | select(.status != "completed")] | length) as $open |
    if $failed > 0 then "\($failed) job(s) FAILED" + (if $open > 0 then ", \($open) still running" else "" end)
    elif $open > 0 then "\($open) job(s) still running, none failed so far"
    else "all jobs passed" end' <<<"${jobs}")"
gh api "repos/${repo}/actions/runs/${run}" --jq \
    "\"## finterm \(.head_branch) @ \(.head_sha[:9]) — ${verdict}\n\nRun \(.id), started \(.run_started_at). \(.html_url)\n\""

echo "| Job | Result | Minutes | Failed or running step |"
echo "|---|---|---|---|"
jq -r '.[] |
    def mins(a; b): if a and b then (((b | fromdate) - (a | fromdate)) / 60 | . * 10 | round / 10 | tostring) else "" end;
    "| \(.name) | \(if .status == "completed" then .conclusion else .status end) | \(mins(.started_at; .completed_at)) | \(
        [.steps[]? | select(.conclusion == "failure" or .status == "in_progress") | .name] | join("; ")) |"' <<<"${jobs}"

echo
echo "### Checks, by job"
# (Not the steps GitHub adds around ours, nor those another system's job skips.)
jq -r '.[] | select((.steps // []) | length > 0) |
    def mins(a; b): if a and b then (((b | fromdate) - (a | fromdate)) / 60 | . * 10 | round / 10 | tostring) + " min" else "" end;
    "\n**\(.name)**\n",
    (.steps[] | select(.name | test("^(Set up job|Complete job|Post |Checkout$)") | not) |
        select(.conclusion != "skipped") |
        "- \(if .conclusion == "success" then "passed" elif .conclusion == "failure" then "FAILED" elif .conclusion == "cancelled" then "cancelled" elif .status == "in_progress" then "running" else "waiting" end): \(.name) \(mins(.started_at; .completed_at))")' <<<"${jobs}"

# Why, for what failed: the lines the checks wrote as annotations.
failed="$(jq -r '.[] | select(.conclusion == "failure") | "\(.id)\t\(.name)"' <<<"${jobs}")"
if [ -n "${failed}" ]; then
    echo
    echo "### Why"
    while IFS=$'\t' read -r id name; do
        echo
        echo "**${name}**"
        gh api "repos/${repo}/check-runs/${id}/annotations" --jq \
            '.[] | select(.annotation_level == "failure") | select(.message | test("^Process completed with exit code") | not) | "- \(.message)"' || true
    done <<<"${failed}"
fi

echo
echo "### Ready to download"
arts="$(gh api "repos/${repo}/actions/runs/${run}/artifacts?per_page=100" --jq '.artifacts[] | select(.expired == false) | "\(.name)\t\(.size_in_bytes / 1048576 | floor)"')"
if [ -z "${arts}" ]; then
    echo "None yet."
else
    echo "\"-unverified\": an installer as built, before that system's checks have run on it. \"screens\": pictures of the install screens."
    echo
    while IFS=$'\t' read -r name mb; do
        echo "- ${name} (${mb} MB): \`gh run download ${run} --repo ${repo} -n ${name}\`"
    done <<<"${arts}"
fi
