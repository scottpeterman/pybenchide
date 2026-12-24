#!/usr/bin/env python3
"""
test_netmiko.py - one device, one command, for debugger testing.

  python test_netmiko.py denver1.example.com -u admin -k ~/.ssh/id_rsa
  python test_netmiko.py 10.0.0.1 -u admin --password -t juniper_junos

Key auth by default; --password prompts for one instead (or as well).
The SSH agent is never used.
"""

import argparse
import getpass
import sys
from pathlib import Path

from netmiko import ConnectHandler
from netmiko.exceptions import NetmikoAuthenticationException, NetmikoTimeoutException


def build_device(args):
    device = {
        "device_type": args.device_type,
        "host": args.host,
        "port": args.port,
        "username": args.user,
        "allow_agent": False,
        "conn_timeout": 20,
        "fast_cli": False,
    }
    if args.password:
        device["password"] = getpass.getpass(f"Password for {args.user}@{args.host}: ")
    key = Path(args.key).expanduser()
    if key.is_file():
        device["use_keys"] = True
        device["key_file"] = str(key)
    elif not args.password:
        print(f"no key at {key} and no --password", file=sys.stderr)
        sys.exit(3)
    return device


def main():
    parser = argparse.ArgumentParser(description="Arista show version via Netmiko")
    parser.add_argument("host")
    parser.add_argument("-u", "--user", default=getpass.getuser())
    parser.add_argument("-k", "--key", default="~/.ssh/id_rsa")
    parser.add_argument("-p", "--port", type=int, default=22)
    parser.add_argument("-t", "--device-type", default="arista_eos")
    parser.add_argument("--command", default="show version")
    parser.add_argument("--password", action="store_true", help="prompt for password instead of / as well as key")
    args = parser.parse_args()

    device = build_device(args)
    print(sys.executable)
    try:
        with ConnectHandler(**device) as conn:
            prompt = conn.find_prompt()
            output = conn.send_command(args.command)
    except NetmikoAuthenticationException as e:
        print(f"Auth failed: {e}", file=sys.stderr)
        return 1
    except NetmikoTimeoutException as e:
        print(f"Timeout: {e}", file=sys.stderr)
        return 2

    print(f"--- {prompt} {args.command} ---")
    print(output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
