"""A made-up switch to log in to, for the SSH screenshot. Needs paramiko.

    demo_device.py HOST PORT

Any password will do. The names are cities, the addresses and AS numbers are
the ones kept for documentation (RFC 5737, RFC 5398). It prints a line when
it is listening.
"""
import socket
import sys
import threading

import paramiko

NAME = "denver1"
VERSION = """\
Demo switch DS-48
System MAC address: 0000.5e00.5301
Software image version: 1.0
Uptime: 12 weeks, 3 days, 4 hours and 9 minutes
"""
BGP = """\
BGP summary information for VRF default
Router identifier 192.0.2.11, local AS number 64500
Neighbor Status Codes: m - Under maintenance
  Description  Neighbor      V  AS       MsgRcvd  MsgSent  Up/Down  State  PfxRcd
  seattle1     198.51.100.1  4  64501     482113   481950   12w3d    \x1b[32mEstab\x1b[0m     8412
  seattle2     198.51.100.3  4  64501     482097   481951   12w3d    \x1b[32mEstab\x1b[0m     8412
  miami1       198.51.100.5  4  64502     190822   190640    4w6d    \x1b[32mEstab\x1b[0m     3107
  tampa1       198.51.100.7  4  64503       2204     2911   00:14    \x1b[31mActive\x1b[0m
"""
LLDP = """\
Port       Neighbor Device ID     Neighbor Port ID   TTL
Et1        seattle1.example.com   Ethernet49         120
Et2        seattle2.example.com   Ethernet49         120
Et3        miami1.example.com     Ethernet51         120
Et48       denver2.example.com    Ethernet48         120
"""
ANSWERS = {"show version": VERSION, "show ip bgp summary": BGP, "show lldp neighbors": LLDP}


class Device(paramiko.ServerInterface):
    def get_allowed_auths(self, user):
        return "password"

    def check_auth_password(self, user, password):
        return paramiko.AUTH_SUCCESSFUL

    def check_channel_request(self, kind, chanid):
        return paramiko.OPEN_SUCCEEDED

    def check_channel_pty_request(self, *size):
        return True

    def check_channel_window_change_request(self, *size):
        return True

    def check_channel_shell_request(self, channel):
        threading.Thread(target=shell, args=(channel,), daemon=True).start()
        return True


def shell(channel):
    line = b""
    channel.sendall(f"{NAME}#")
    while data := channel.recv(1000):
        for b in data:
            if b != 13:
                line += bytes([b])
                channel.sendall(bytes([b]))
                continue
            said, line = line.decode().strip(), b""
            answer = ANSWERS.get(said, "" if not said else "% Invalid input\n")
            channel.sendall("\r\n" + answer.replace("\n", "\r\n") + f"{NAME}#")


def main():
    key = paramiko.ECDSAKey.generate()
    server = socket.create_server((sys.argv[1], int(sys.argv[2])))
    print("listening", server.getsockname()[1], flush=True)
    keep = []
    while True:
        sock, _ = server.accept()
        transport = paramiko.Transport(sock)
        transport.add_server_key(key)
        transport.start_server(server=Device())
        keep.append(transport)


main()
