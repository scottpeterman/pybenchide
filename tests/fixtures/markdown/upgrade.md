# Switch upgrade: denver1

| Field | Value |
|---|---|
| Device | denver1, 192.0.2.11 |
| Method | One reload, in the window |
| Risk | Medium: one path while it restarts |

## Before

```
show version
show interfaces status | include connected
```

1. The version it runs now.
2. Every uplink connected.

Validate: both uplinks are up before going on.

## The change

Copy the image first, and check it with `verify /md5`.

Warning: a reload drops everything that is on this switch alone.

- [x] Image copied
- [ ] Reloaded
- [ ] Uplinks back

## After

| Check | Before | After | Back out? |
|---|---:|---:|:---:|
| Uplinks | 2 | | fewer than 2 |
| MAC addresses | 1,204 | | under 90% |
| Errors | 0 | | any more |

> [!CAUTION]
> Keep the old image until the next day.

See [the release notes](https://example.com/notes), [the checks](#before) or [denver2](denver2.md#after).
