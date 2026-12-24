"""What is offered to a server: today's algorithms, and with "Allow legacy
ciphers" what old gear needs as well.

From terminaltelemetry2's ssh/client.py (same author, GPLv3), which had it from
netlapse and Secure Cartography.

PARAMIKO IS PINNED TO 4.0.0, and cryptography below 52. paramiko 5 drops
the SHA-1 signatures, and 3DES comes from cryptography, which may drop it in
any release. tests/python/test_ssh_plugin.py connects to servers that speak
nothing else, so a change of either pin that loses one is seen.
paramiko 4 has no DSA: a device with only an ssh-dss host key can't be reached.
"""
import logging
import threading
import time

import paramiko
from paramiko.auth_handler import AuthOnlyHandler

# Its tracebacks, that is: describe() and the error say it in the log.
logging.getLogger("paramiko").addHandler(logging.NullHandler())

SERVICE_TIMEOUT = 30

# What today's OpenSSH offers by default, as far as paramiko has it.
KEX = (
    "curve25519-sha256@libssh.org",
    "ecdh-sha2-nistp256", "ecdh-sha2-nistp384", "ecdh-sha2-nistp521",
    "diffie-hellman-group16-sha512",
    "diffie-hellman-group-exchange-sha256",
    "diffie-hellman-group14-sha256",
)
CIPHERS = (
    "aes128-ctr", "aes192-ctr", "aes256-ctr",
    "aes256-gcm@openssh.com", "aes128-gcm@openssh.com",
)
MACS = (
    "hmac-sha2-256", "hmac-sha2-512",
    "hmac-sha2-256-etm@openssh.com", "hmac-sha2-512-etm@openssh.com",
    "hmac-sha1",
)
HOST_KEYS = (
    "ssh-ed25519",
    "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521",
    "rsa-sha2-512", "rsa-sha2-256",
)
# And what "Allow legacy ciphers" adds.
OLD_KEX = (
    "diffie-hellman-group14-sha1",
    "diffie-hellman-group-exchange-sha1",
    "diffie-hellman-group1-sha1",
)
OLD_CIPHERS = ("aes128-cbc", "aes256-cbc", "aes192-cbc", "3des-cbc")
OLD_MACS = ("hmac-md5", "hmac-sha1-96", "hmac-md5-96")
OLD_HOST_KEYS = ("ssh-rsa",)
RSA_SHA2 = ("rsa-sha2-512", "rsa-sha2-256")

_WEAK = ("-cbc", "group1-sha1", "group14-sha1", "group-exchange-sha1", "hmac-md5", "hmac-sha1",
         "ssh-rsa")


# What it is called, paramiko's name for the server's list, and ours.
OFFERED = (
    ("key exchange", "kex_algo_list", KEX, OLD_KEX),
    ("host key", "server_key_algo_list", HOST_KEYS, OLD_HOST_KEYS),
    ("cipher", "client_encrypt_algo_list", CIPHERS, OLD_CIPHERS),
    ("MAC", "client_mac_algo_list", MACS, OLD_MACS),
)


class _Auth(AuthOnlyHandler):
    refused = False  # the server said no, whether or not it then hung up

    def _parse_userauth_failure(self, m):
        self.refused = True
        super()._parse_userauth_failure(m)

    def send_auth_request(self, username, method, finish_message=None):
        """paramiko's, but ready for the answer before asking: it makes the
        event afterwards, and waits out the whole auth_timeout for an answer
        that was quicker than that."""
        self.auth_method = method
        self.username = username
        self.auth_event = event = threading.Event()
        self.refused = False
        m = paramiko.Message()
        m.add_byte(paramiko.common.cMSG_USERAUTH_REQUEST)
        m.add_string(username)
        m.add_string("ssh-connection")
        m.add_string(method)
        if finish_message:  # auth_none has nothing to add, and passes none
            finish_message(m)
        self.transport._send_message(m)
        return self.wait_for_response(event)

    def _choose_fallback_pubkey_algorithm(self, key_type, my_algos):
        return my_algos[0]  # connection.py has left only the ones to try


class Transport(paramiko.ServiceRequestingTransport):
    """One service request for a connection, as RFC 4253 has it. paramiko's
    usual Transport sends another before every login. OpenSSH lets that pass;
    stricter servers hang up at the second, which here is the password, since
    the first asks how one may log in.

    It also remembers what paramiko only logs or forgets, so that the user can
    be told: the key exchange, and what the server said on hanging up."""
    kex = ""
    offers = None  # what the server said it has: see OFFERED
    goodbye = ""

    def get_auth_handler(self):
        return _Auth(self)

    def ensure_session(self):
        # paramiko's waits for ever if the connection ends here.
        if not self.is_active():
            raise paramiko.SSHException("the connection was closed")
        if self._service_userauth_accepted:
            return
        self.auth_handler = self.get_auth_handler()
        m = paramiko.Message()
        m.add_byte(paramiko.common.cMSG_SERVICE_REQUEST)
        m.add_string("ssh-userauth")
        self._send_message(m)
        end = time.monotonic() + SERVICE_TIMEOUT
        while not self._service_userauth_accepted:
            if not self.is_active():
                raise paramiko.SSHException("the connection was closed before any login")
            if time.monotonic() > end:
                raise paramiko.SSHException(f"no answer about logging in in {SERVICE_TIMEOUT} s")
            time.sleep(0.02)

    def _parse_disconnect(self, m):
        code, self.goodbye = m.get_int(), m.get_text().strip()
        self._log(logging.INFO, f"Disconnect (code {code}): {self.goodbye}")

    def _really_parse_kex_init(self, m, ignore_first_byte=False):
        parsed = super()._really_parse_kex_init(m, ignore_first_byte)
        if self.offers is None:
            self.offers = {what: [a for a in parsed[key]
                                  if a and not a.startswith(("ext-info-", "kex-strict-"))]
                           for what, key, _, _ in OFFERED}
        return parsed

    @property
    def kex_engine(self):
        return self._engine

    @kex_engine.setter
    def kex_engine(self, engine):
        self._engine = engine
        for name, kind in self._kex_info.items():
            if type(engine) is kind:
                self.kex = name


def missing():
    """What is in the lists above and this paramiko can't do."""
    t = paramiko.Transport
    return ([k for k in KEX + OLD_KEX if k not in t._kex_info] +
            [c for c in CIPHERS + OLD_CIPHERS if c not in t._cipher_info] +
            [m for m in MACS + OLD_MACS if m not in t._mac_info] +
            [k for k in HOST_KEYS + OLD_HOST_KEYS if k not in t._key_info])


def offer(transport, known_types=(), legacy=False, old_first=False):
    """Sets what `transport` offers. The types of host key already known for
    the server go first, as OpenSSH does it: a server with several keys would
    otherwise show another one than last time, and look like a new host.

    `old_first` is for a device that has just failed at something newer that
    it said it could do: the old ones are then what is agreed on, and it is
    not asked for an RSA host key signed any other way than SHA-1."""
    options = transport.get_security_options()
    have = paramiko.Transport

    def pick(new, old, known):
        both = (old + new if old_first else new + old) if legacy else new
        return tuple(a for a in both if a in known)
    options.kex = pick(KEX, OLD_KEX, have._kex_info)
    options.ciphers = pick(CIPHERS, OLD_CIPHERS, have._cipher_info)
    options.digests = pick(MACS, OLD_MACS, have._mac_info)
    keys = pick(HOST_KEYS, OLD_HOST_KEYS, have._key_info)
    if legacy and old_first:
        keys = tuple(k for k in keys if k not in RSA_SHA2)
    known = {a for t in known_types for a in (RSA_SHA2 + ("ssh-rsa",) if t == "ssh-rsa" else (t,))}
    options.key_types = tuple(sorted(keys, key=lambda k: k not in known))  # stable


def nothing_shared(transport, legacy):
    """(why there is no agreeing with this server, in words, or "" if it isn't
    that; whether allowing the legacy ones would do)"""
    if not transport.offers:
        return "", False
    lacking, helps = [], True
    for what, _, new, old in OFFERED:
        theirs = transport.offers[what]
        if any(a in theirs for a in (new + old if legacy else new)):
            continue
        lacking.append((what, ", ".join(theirs) or "none"))
        helps = helps and any(a in theirs for a in old)
    if not lacking:
        return "", False
    helps = helps and not legacy
    # The first line is all that fits the status line.
    lines = [f"no {' or '.join(what for what, _ in lacking)} in common",
             *(f"  {what}: it has {theirs}" for what, theirs in lacking)]
    if not helps:
        lines.append("This plugin has none of those, legacy ciphers included." if legacy else
                     "Allow legacy ciphers would not be enough.")
    return "\n".join(lines), helps


def describe(transport):
    """For the log: what the server is, what it has and what was agreed."""
    lines = [f"server: {transport.remote_version or 'did not say what it is'}"]
    lines += [f"  {what}: {', '.join(names)}" for what, names in (transport.offers or {}).items()]
    agreed = [transport.kex, transport.host_key_type, transport.local_cipher, transport.local_mac]
    if any(agreed):
        lines.append("  agreed: " + ", ".join(a for a in agreed if a))
    return "\n".join(lines)


def weak(transport):
    """The names of what was agreed that is no longer considered safe."""
    used = [transport.kex, transport.local_cipher, transport.local_mac, transport.host_key_type]
    return [u for u in used if u and any(w in u for w in _WEAK)]
