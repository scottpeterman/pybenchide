"""What SQL Bench remembers, in its data folder: the databases opened before,
the last SQL that was run, and what was run lately."""
import json
import os


KEPT = 50        # statements
LONGEST = 20000  # characters of one that is kept


class Store:
    def __init__(self, folder):
        self._file = folder / "connections.json"
        self._sql = folder / "last.sql"
        self._recent = folder / "recent.json"
        self.connections = []  # {"path": ..., "readonly": bool}
        try:
            for c in json.loads(self._file.read_text(encoding="utf-8")):
                self.connections.append({"path": str(c["path"]),
                                         "readonly": c.get("readonly") is not False})
        except FileNotFoundError:
            pass
        except (OSError, ValueError, TypeError, KeyError) as e:
            print(f"{self._file} was not read: {e!r}")

    def find(self, path):
        return next((c for c in self.connections if c["path"] == path), None)

    def add(self, path):
        found = self.find(path)
        if found is None:
            found = {"path": path, "readonly": True}
            self.connections.append(found)
            self.save()
        return found

    def remove(self, path):
        self.connections = [c for c in self.connections if c["path"] != path]
        self.save()

    def save(self):
        self._write(self._file, json.dumps(self.connections, indent=2))

    @property
    def recent(self):
        """The latest first."""
        try:
            got = json.loads(self._recent.read_text(encoding="utf-8"))
            return [s for s in got if isinstance(s, str)]
        except FileNotFoundError:
            return []
        except (OSError, ValueError, TypeError) as e:
            print(f"{self._recent} was not read: {e!r}")
            return []

    def ran(self, sql):
        """Returns whether it is the first."""
        recent = self.recent
        if len(sql) <= LONGEST:
            self._write(self._recent, json.dumps(
                [sql, *(s for s in recent if s != sql)][:KEPT], indent=2))
        return not recent

    def forget(self, sql=None):
        """One of them, or all."""
        self._write(self._recent, json.dumps(
            [s for s in self.recent if sql is not None and s != sql], indent=2))

    @property
    def sql(self):
        try:
            return self._sql.read_text(encoding="utf-8")
        except OSError:
            return ""

    @sql.setter
    def sql(self, text):
        self._write(self._sql, text)

    @staticmethod
    def _write(path, text):
        # Whole or not at all: another tab may be reading it.
        part = path.with_name(f"{path.name}.{os.getpid()}.part")
        part.write_text(text, encoding="utf-8")
        os.replace(part, path)
