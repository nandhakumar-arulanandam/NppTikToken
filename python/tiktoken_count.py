# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Nandha Kumar Arulanandam (https://github.com/nandhakumar-arulanandam)
import argparse
import sys


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", required=True)
    parser.add_argument("--spans", action="store_true", help="Emit token byte spans (UTF-8) on second line")
    args = parser.parse_args()

    try:
        import tiktoken
    except ImportError:
        sys.stdout.write("ERR_IMPORT\n")
        sys.stdout.flush()
        return 1

    enc = None
    try:
        enc = tiktoken.encoding_for_model(args.model)
    except Exception:
        try:
            enc = tiktoken.get_encoding(args.model)
        except Exception:
            pass
    if enc is None:
        # GPT-5 family uses o200k_base; point releases may not be in older tiktoken maps yet.
        m = args.model
        if m.startswith("gpt-5") or m.startswith("chatgpt-5"):
            try:
                enc = tiktoken.get_encoding("o200k_base")
            except Exception:
                enc = None
    if enc is None:
        sys.stdout.write("ERR_MODEL\n")
        sys.stdout.flush()
        return 2

    data = sys.stdin.buffer.read()
    text = data.decode("utf-8", errors="replace")
    try:
        token_ids = enc.encode(text, disallowed_special=())
    except Exception:
        sys.stdout.write("ERR_ENCODE\n")
        sys.stdout.flush()
        return 3

    n = len(token_ids)
    if not args.spans:
        sys.stdout.write(str(n) + "\n")
        sys.stdout.flush()
        return 0

    flat = []
    pos = 0
    for tid in token_ids:
        piece = enc.decode_single_token_bytes(tid)
        start = pos
        end = pos + len(piece)
        flat.append(str(start))
        flat.append(str(end))
        pos = end

    sys.stdout.write(str(n) + "\n")
    sys.stdout.write(",".join(flat) + "\n")
    sys.stdout.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
