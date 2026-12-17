"""Offline regression tests for the Bedrock recipe importer (standard library)."""
import json
from pathlib import Path
import tempfile
import unittest
from import_recipes import import_directory, import_packed, jsonc, parse_recipe, read_brarchive, DEFAULT_TAGS
import struct


def shaped(output="iron_pickaxe"):
    return {"format_version": "1.20", "minecraft:recipe_shaped": {
        "tags": ["crafting_table"], "pattern": ["XXX", " # ", " # "],
        "key": {"X": {"item": "iron_ingot"}, "#": {"item": "stick"}}, "result": {"item": output}}}


class ImportTests(unittest.TestCase):
    def test_shaped_totals_are_counted_from_pattern(self):
        output, count, groups, _, _ = parse_recipe(shaped(), DEFAULT_TAGS)
        self.assertEqual((output, count), ("minecraft:iron_pickaxe", 1))
        self.assertEqual(groups, [(2, ("minecraft:stick",)), (3, ("minecraft:iron_ingot",))])

    def test_tags_shapeless_and_actual_output_count(self):
        doc = {"minecraft:recipe_shapeless": {"tags": ["crafting_table"], "ingredients": [{"tag": "minecraft:planks", "count": 2}], "result": {"item": "stick", "count": 4}}}
        recipe = parse_recipe(doc, DEFAULT_TAGS)
        self.assertEqual(recipe[1], 4)
        self.assertEqual(len(recipe[2][0][1]), 12)
        doc["minecraft:recipe_shapeless"]["ingredients"][0]["tag"] = "custom:unknown"
        with self.assertRaises(ValueError):
            parse_recipe(doc, DEFAULT_TAGS)

    def test_metadata_containers_stations_and_malformed_grid_are_refused(self):
        mutations = [
            lambda r: r["key"]["X"].update(data=0),
            lambda r: r["key"]["X"].update(item="milk_bucket"),
            lambda r: r.update(tags=["stonecutter"]),
            lambda r: r.update(pattern=["XXXX"]),
            lambda r: r["result"].update(data=1),
            lambda r: r["result"].update(count=True),
            lambda r: r["key"].update(Y={"item": "dirt"}),
        ]
        for mutate in mutations:
            doc = shaped()
            mutate(doc["minecraft:recipe_shaped"])
            with self.subTest(doc=doc), self.assertRaises(ValueError):
                parse_recipe(doc, DEFAULT_TAGS)

    def test_comments_keep_string_content(self):
        self.assertEqual(jsonc('{/* comment */"url":"https://example.test/a//b",// line\n"text":"quote\\\"//"}'), {"url": "https://example.test/a//b", "text": 'quote"//'})

    def test_directory_reports_skips_and_selects_priority_deterministically(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "a.json").write_text(json.dumps(shaped()), encoding="utf-8")
            preferred = shaped()
            preferred["minecraft:recipe_shaped"]["priority"] = -1
            (root / "b.json").write_text(json.dumps(preferred), encoding="utf-8")
            (root / "bad.json").write_text('{"broken":true}', encoding="utf-8")
            catalog, report = import_directory(root)
            self.assertTrue(catalog.startswith("BARITONE_RECIPES 1\n"))
            self.assertIn('"minecraft:iron_ingot"', catalog)
            self.assertEqual(report["imported_outputs"], 1)
            self.assertEqual(report["selected_recipes"]["minecraft:iron_pickaxe"], "b.json")
            self.assertEqual(len(report["skipped"]), 1)
            self.assertEqual(len(report["alternative_recipes"]), 1)


def write_brarchive(path, entries):
    """Build a minimal packed archive with the game's 256-byte directory records."""
    payload = b""
    records = []
    for name, content in entries:
        records.append((name, len(payload), len(content)))
        payload += content
    out = bytearray(b"\x7d\x27\x25\xb1\xa0\x52\x70\x26" + struct.pack("<II", len(records), 1))
    for name, offset, size in records:
        record = bytearray(256)
        record[0] = len(name)
        record[1:1 + len(name)] = name.encode()
        struct.pack_into("<II", record, 248, offset, size)
        out += record
    out += payload
    path.write_bytes(bytes(out))


class PackedImportTests(unittest.TestCase):
    def test_legacy_variant_data_and_group(self):
        doc = {"format_version": "1.12", "minecraft:recipe_shaped": {
            "description": {"identifier": "minecraft:acacia_planks"}, "tags": ["crafting_table"],
            "group": "planks", "pattern": ["#"],
            "key": {"#": {"item": "minecraft:log2", "data": 0}},
            "result": {"item": "minecraft:planks", "data": 4, "count": 4}}}
        output, count, groups, _, _ = parse_recipe(doc, DEFAULT_TAGS)
        self.assertEqual((output, count), ("minecraft:acacia_planks", 4))
        self.assertEqual(groups, [(1, ("minecraft:acacia_log",))])

    def test_bare_legacy_planks_means_any_planks(self):
        doc = {"minecraft:recipe_shaped": {
            "tags": ["crafting_table"], "pattern": ["A", "A"],
            "key": {"A": {"item": "minecraft:planks"}}, "result": {"item": "stick", "count": 4}}}
        _, _, groups, _, _ = parse_recipe(doc, DEFAULT_TAGS)
        self.assertEqual(len(groups[0][1]), 12)

    def test_dye_stone_and_colored_family_variants(self):
        # dye aux 18 is the modern blue alias; 7 is legacy light gray.
        doc = {"minecraft:recipe_shapeless": {
            "tags": ["crafting_table"],
            "ingredients": [{"item": "minecraft:dye", "data": 18}, {"item": "minecraft:dye", "data": 7}],
            "result": {"item": "minecraft:wool", "data": 11}}}
        output, _, groups, _, _ = parse_recipe(doc, DEFAULT_TAGS)
        self.assertEqual(output, "minecraft:blue_wool")
        self.assertEqual(groups, [(1, ("minecraft:blue_dye",)), (1, ("minecraft:light_gray_dye",))])
        doc2 = {"minecraft:recipe_shaped": {
            "tags": ["crafting_table"], "pattern": ["#"],
            "key": {"#": {"item": "minecraft:stone", "data": 5}},
            "result": {"item": "minecraft:stained_hardened_clay", "data": 15}}}
        output2, _, groups2, _, _ = parse_recipe(doc2, DEFAULT_TAGS)
        self.assertEqual(output2, "minecraft:black_terracotta")
        self.assertEqual(groups2, [(1, ("minecraft:andesite",))])

    def test_brarchive_roundtrip_and_layer_override(self):
        stick = json.dumps({"minecraft:recipe_shaped": {
            "tags": ["crafting_table"], "pattern": ["A", "A"],
            "key": {"A": {"item": "minecraft:planks", "data": 0}}, "result": {"item": "stick", "count": 4}}}).encode()
        newer_stick = json.dumps({"minecraft:recipe_shaped": {
            "tags": ["crafting_table"], "pattern": ["A", "A"],
            "key": {"A": {"item": "minecraft:planks", "data": 1}}, "result": {"item": "stick", "count": 2}}}).encode()
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            base = root / "vanilla" / "__brarchive"
            base.mkdir(parents=True)
            write_brarchive(base / "recipes.brarchive", [("stick.json", stick)])
            layer = root / "vanilla_1.26.71" / "__brarchive"
            layer.mkdir(parents=True)
            write_brarchive(layer / "recipes.brarchive", [("stick.json", newer_stick)])
            entries = read_brarchive(base / "recipes.brarchive")
            self.assertEqual(entries["stick.json"], stick)
            catalog, report = import_packed(root)
            self.assertEqual(report["layers"], ["vanilla", "vanilla_1.26.71"])
            # The newest layer wins: 2 sticks from spruce planks.
            self.assertIn('"minecraft:stick" 2 1 2 1 "minecraft:spruce_planks"', catalog)
            # A bare .brarchive file imports directly too.
            catalog2, _ = import_packed(base / "recipes.brarchive")
            self.assertIn('"minecraft:oak_planks"', catalog2)


if __name__ == "__main__":
    unittest.main()
