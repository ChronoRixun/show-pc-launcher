"""Start the local server using the launcher's profile folder."""

import argparse
import json
from pathlib import Path
import sys

# Embedded Python omits the script directory from sys.path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import cards
import server


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("generate-keys", "run", "start-over"))
    parser.add_argument("state", type=Path)
    args, remaining = parser.parse_known_args()
    state = args.state.resolve(strict=True)
    if args.action == "start-over":
        options = argparse.ArgumentParser(add_help=False)
        options.add_argument("--json", action="store_true", required=True)
        options.add_argument("--profile", required=True, choices=("player",))
        # Only servers with the start-over-v1 capability have this module.
        from start_over import start_over_command
        code, answer = start_over_command(state, options.parse_args(remaining).profile)
        print(json.dumps(answer))
        sys.exit(code)
    keys = state / "keys"
    server.generate_keys(keys)
    if args.action == "generate-keys":
        if remaining:
            parser.error("Unexpected arguments for generate-keys")
        return

    launch = argparse.ArgumentParser(add_help=False)
    launch.add_argument("--version", required=True, choices=("1.00",))
    launch.add_argument("--roster-source", required=True, type=Path)
    play, _ = launch.parse_known_args(remaining)
    game = play.roster_source.resolve(strict=True).parent.parent
    catalogue = state / "catalogue-local.json"
    if not catalogue.is_file():
        data = json.dumps(cards.build_catalogue(game), ensure_ascii=False, indent=2) + "\n"
        pending = catalogue.with_suffix(".tmp")
        pending.write_text(data, encoding="utf-8")
        pending.replace(catalogue)

    server.PROFILE_DIR = state / "profiles"
    server.ROSTER_CACHE = state / "content"
    sys.argv = [str(Path(server.__file__)), *remaining, "--keys", str(keys),
                "--card-catalog", str(catalogue)]
    server.main()


if __name__ == "__main__":
    main()
