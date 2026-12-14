import json, subprocess, sys, time, urllib.request
cred = subprocess.run(["git", "credential", "fill"], input="protocol=https\nhost=github.com\nusername=laceydelucia\n\n", capture_output=True, text=True, cwd="/Users/laceydelucia/RangeReduce").stdout
tok = dict(l.split("=", 1) for l in cred.splitlines() if "=" in l)["password"]
REPO = "laceydelucia/RangeReduce"
def api(method, path, body=None):
    req = urllib.request.Request(f"https://api.github.com/repos/{REPO}{path}", method=method, data=json.dumps(body).encode() if body is not None else None,
        headers={"Authorization": f"Bearer {tok}", "Accept": "application/vnd.github+json", "Content-Type": "application/json", "User-Agent": "rr-pr"})
    try:
        with urllib.request.urlopen(req) as r: return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e: return e.code, json.loads(e.read() or b"{}")
if __name__ == "__main__":
    s, r = api("GET", "")
    print(s, r.get("full_name"), "fork:", r.get("fork"), "default:", r.get("default_branch"), "perm:", r.get("permissions"))
    s, r = api("GET", "/pulls?state=all&per_page=5"); print("existing PRs:", s, [(p["number"], p["title"][:40], p["state"]) for p in r] if s == 200 else r)
