"""What SQL Bench remembers, in its data folder: the databases opened before
and the last SQL that was run."""
import json
import os


class Store:
    def __init__(self, folder):
        self._file = folder / "connections.json"
        self._sql = folder / "last.sql"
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
