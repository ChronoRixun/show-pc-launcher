import json
import sys
import time
from pathlib import Path

_, option, folder, command, output = sys.argv
assert (option, command, output) == ("--run", "start-over", "--json")
case = Path(folder).name
print("Fixture diagnostic", file=sys.stderr)

if case == "timeout":
    time.sleep(60)

reply = dict(schema=1, command="start-over", ok=True, error=None,
             kept=["dd-state.before-reset-20261224-101500.json"], nothing_to_reset=False)
if case == "empty":
    reply.update(kept=[], nothing_to_reset=True)
if case == "refused":
    reply.update(ok=False, error="Progress is in use.", kept=[])
if case == "extra line":
    print("This is not part of the reply.")
if case == "too large":
    print("x" * 65537)

print(json.dumps(reply))
sys.exit(1 if case in ("refused", "wrong exit") else 0)
