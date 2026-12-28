# Copyright 2026 codeiou
# SPDX-License-Identifier: LGPL-2.1-or-later

import unittest

from rustgen import Generator, StructObj


def parse_word(repr_type: str, *fields: str) -> StructObj:
    source = f"#[derive(Default)]\n#[repr({repr_type})]\nstruct FuWord {{\n"
    source += "".join(f"    {field},\n" for field in fields) + "}\n"
    generator = Generator("test.h", {})
    generator.process_input(source)
    return generator.struct_objs["FuWord"]


class TestRustgen(unittest.TestCase):
    def test_integer_repr(self):
        word = parse_word("u16le", "length: u8 = $struct_size", "mode: u4")
        self.assertEqual(word.size, 2)
        self.assertEqual(word.items[0].default, "2")

    def test_other_repr(self):
        for repr_type in ("C", "C,packed", "packed"):
            with self.subTest(repr_type=repr_type):
                self.assertEqual(parse_word(repr_type, "tag: u16").size, 2)
                self.assertEqual(parse_word(repr_type, "mode: u4").size, 4)

    def test_invalid_word(self):
        for repr_type, fields, message in (
            ("u8", ["minor: u5", "major: u4"], "bit fields of FuWord exceed u8"),
            ("C, packed", ["low: u20", "high: u20"], "bit fields of FuWord exceed"),
            ("u16le", ["tag: u8"], "size of FuWord does not match u16le"),
            ("u16le", ["unused: [u8; 0]", "tag: u8"], "invalid array length: unused"),
            ("u16le", ["unused: [u8; 0]", "mode: u4"], "invalid bit field: unused"),
            ("u16le", ["unused: [u8; 1]", "mode: u4"], "invalid bit field: unused"),
            ("u16le", ["minor: u12be", "major: u4"], "conflicting endian for minor"),
            ("u64le", ["mode: u4"], "invalid struct repr for FuWord: u64le"),
            ("C, packed", ["mode: u4", "tail: u8"], "FuWord needs an integer repr"),
            ("C, packed", ["tag: u16be", "mode: u4be"], "FuWord needs an integer repr"),
        ):
            with (
                self.subTest(repr_type=repr_type, fields=fields),
                self.assertRaisesRegex(ValueError, message),
            ):
                parse_word(repr_type, *fields)


if __name__ == "__main__":
    unittest.main()
