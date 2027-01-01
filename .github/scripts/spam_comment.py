"""Deletes a comment that tells people to download and run a script, and blocks its author when that is possible.

Run by .github/workflows/spam-comments.yml. The comment is read from the event file and only ever handled as text.
"""
import json
import os
import re
import subprocess

RUN = r"\b(?:iex|invoke-expression)\b"
DOWNLOAD = r"\b(?:irm|iwr|curl|wget|invoke-restmethod|invoke-webrequest|downloadstring|downloadfile)\b"
SPAM = re.compile(
    rf"{RUN}.{{0,300}}?{DOWNLOAD}|{DOWNLOAD}.{{0,300}}?{RUN}"
    r"|\bmshta\b.{0,40}?https?:"
    r"|\b(?:powershell|pwsh)\b[^\n]{0,200}?\s-e(?:c|nc|ncodedcommand)?\s+[a-z0-9+/=]{40,}",
    re.IGNORECASE | re.DOTALL,
)


def is_spam(body):
    # PowerShell ignores these inside a command name (i`ex, i^ex, 'i'ex), so they must not hide one.
    return bool(SPAM.search(re.sub(r"[`^'\"]", "", body)))


def without_quotes(body):
    return "\n".join(line for line in body.splitlines() if not line.lstrip().startswith(">"))


def gh(*args, token=None):
    env = dict(os.environ, GH_TOKEN=token) if token else None
    return subprocess.run(["gh", "api", *args], check=True, capture_output=True, text=True, env=env).stdout


def main():
    with open(os.environ["GITHUB_EVENT_PATH"], encoding="utf-8") as f:
        event = json.load(f)
    comment = event["comment"]
    body = comment["body"] or ""
    login = comment["user"]["login"]
    repo = event["repository"]["full_name"]
    if not is_spam(body):
        print("Not spam.")
        return

    gh("-X", "DELETE", f"repos/{repo}/issues/comments/{comment['id']}")
    print(f"::notice::Deleted a spam comment by {login} on #{event['issue']['number']}")

    # Somebody who quotes the spam to warn others, or who has reported an issue here, is not a bot.
    if not is_spam(without_quotes(body)):
        print("Only quoted: not blocking.")
        return
    if json.loads(gh(f"repos/{repo}/issues?creator={login}&state=all&per_page=1")):
        print("Has opened issues here: not blocking.")
        return
    token = os.environ.get("BLOCK_TOKEN")
    if not token:
        print(f"::warning::SPAM_BLOCK_TOKEN is not set, {login} is not blocked")
        return
    try:
        gh("-X", "PUT", f"orgs/{event['repository']['owner']['login']}/blocks/{login}", token=token)
        print(f"::notice::Blocked {login}")
    except subprocess.CalledProcessError as error:
        if "already been blocked" not in error.stdout + error.stderr:
            print(f"::warning::Could not block {login}: {error.stderr.strip()}")


if __name__ == "__main__":
    main()
