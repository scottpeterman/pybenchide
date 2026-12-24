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

import paramiko

# Its tracebacks, that is: describe() and the error say it in the log.
logging.getLogger("paramiko").addHandler(logging.NullHandler())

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


class Transport(paramiko.Transport):
    """paramiko's, which forgets the key exchange once it is over: remembered
    here so that the user can be told of an old one."""
    kex = ""
    offers = None  # what the server said it has: see OFFERED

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
    """Why there is no agreeing with this server, in words; "" if it isn't that."""
    if not transport.offers:
        return ""
    lacking, helps = [], True
    for what, _, new, old in OFFERED:
        theirs = transport.offers[what]
        if any(a in theirs for a in (new + old if legacy else new)):
            continue
        lacking.append(f"  {what}: it has {', '.join(theirs) or 'none'}")
        helps = helps and any(a in theirs for a in old)
    if not lacking:
        return ""
    if legacy:
        advice = "Those are not in this plugin, legacy ciphers included."
    elif helps:
        advice = "Check Allow legacy ciphers, and connect again."
    else:
        advice = "Allow legacy ciphers would not be enough."
    return "\n".join(["it only has algorithms that were not offered to it.", *lacking, advice])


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
