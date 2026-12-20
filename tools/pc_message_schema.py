"""Validate a private PC message table and resolve message IDs to type names.

The table comes from pc_messages.py and stays in ignored build storage. This
reads descriptor metadata; it does not interpret retail network packets.
"""

import argparse
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class MessageType:
    name: str
    fields: tuple[tuple[int, int], ...]


@dataclass(frozen=True)
class Schema:
    protocol_hash: int
    types: dict[int, MessageType]
    messages: dict[int, int]

    def resolve(self, message_id):
        index = self.messages.get(message_id)
        return self.types[index] if index is not None else None


def load_schema(path: Path) -> Schema:
    protocol_hash = None
    types = {}
    fields = {}
    messages = {}
    current = None
    for line in path.read_text(encoding="ascii").splitlines():
        parts = line.split("\t")
        if parts[0] == "hash" and len(parts) == 2 and protocol_hash is None:
            protocol_hash = int(parts[1])
        elif parts[0] == "type" and len(parts) == 4:
            index = int(parts[1])
            if index in types or not parts[2] or parts[3] not in ("0", "1"):
                raise ValueError("invalid type")
            types[index] = parts[2]
            fields[index] = []
            current = index
        elif parts[0] == "field" and len(parts) == 10 and current is not None:
            values = tuple(int(value) for value in parts[1:])
            fields[current].append(values[:2])
        elif parts[0] == "message" and len(parts) == 3:
            message_id, index = int(parts[1]), int(parts[2])
            if message_id in messages or not 0 < message_id <= 1023:
                raise ValueError("invalid message")
            messages[message_id] = index
            current = None
        else:
            raise ValueError("invalid table row")
    if protocol_hash is None or not 0 <= protocol_hash <= 0xFFFFFFFF or not messages:
        raise ValueError("incomplete message table")
    if any(index not in types for index in messages.values()):
        raise ValueError("unknown message type")
    if any(child not in types for group in fields.values() for field in group for child in field):
        raise ValueError("unknown field type")
    return Schema(protocol_hash,
                  {index: MessageType(name, tuple(fields[index])) for index, name in types.items()},
                  messages)


def matches_install(schema: Schema, root: Path) -> bool:
    """Re-read the local program so a stale private table cannot be used."""
    from client_build import inspect_install
    from data_inventory import TARGET
    from pc_image import Image
    from pc_messages import Messages

    if inspect_install(root) != {"status": "candidate", "platforms": ["Windows"], "version": TARGET}:
        return False
    current = Messages(Image.open(root / "x64" / "Diablo III64.exe"))
    if schema.protocol_hash != current.hash() or len(schema.messages) != len(current.messages):
        return False
    return all((found := schema.resolve(message_id)) is not None and
               found.name == current.name(descriptor) and
               len(found.fields) == len(current.fields(descriptor))
               for message_id, (descriptor, _) in current.messages.items())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("table", type=Path, help="private pc_messages.py output below build")
    parser.add_argument("--id", type=int, action="append", default=[])
    parser.add_argument("--install", type=Path, help="verify the table against this local installation")
    args = parser.parse_args()
    try:
        schema = load_schema(args.table)
    except (OSError, UnicodeError, ValueError):
        parser.exit(2, "pc_schema: invalid private table\n")
    if args.install:
        try:
            if not matches_install(schema, args.install):
                parser.exit(2, "pc_schema: table does not match the installed client\n")
        except (OSError, ValueError, IndexError, OverflowError):
            parser.exit(2, "pc_schema: could not verify the installed client\n")
    print(f"pc_schema: messages={len(schema.messages)} types={len(schema.types)} hash={schema.protocol_hash}")
    for message_id in args.id:
        found = schema.resolve(message_id)
        print(f"{message_id}: {found.name if found else 'unknown'}"
              + (f" fields={len(found.fields)}" if found else ""))


if __name__ == "__main__":
    main()
