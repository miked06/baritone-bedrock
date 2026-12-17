"""Import local Bedrock recipes into a Baritone planning catalog.

Reads a matching game/behavior-pack recipes source, never downloads or changes
Minecraft files. Supported inputs, in detection order:

- a ``recipes.brarchive`` file (the packed format used by current game builds),
- a behavior pack folder containing ``__brarchive/recipes.brarchive``,
- a ``data/behavior_packs`` folder: every ``vanilla_<version>`` layer is applied
  in ascending version order over the base ``vanilla`` pack,
- a plain recipes directory of loose ``*.json`` files.

Legacy item ids with variant numbers (``"planks"`` with ``data`` 4) are mapped
to today's names, and the cosmetic ``group`` field is accepted. Unsupported
metadata, unlock conditions, container returns and unresolved tags are reported
instead of guessed. Native crafting remains authoritative.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import struct

MAX_OUTPUTS = 2048
ID = re.compile(r"[a-z0-9_]+:[a-z0-9_]+(?:[./-][a-z0-9_]+)*\Z")
WOODS = ("oak", "spruce", "birch", "jungle", "acacia", "dark_oak", "mangrove", "cherry", "pale_oak", "crimson", "warped", "bamboo")
DEFAULT_TAGS = {
    "minecraft:planks": [f"minecraft:{wood}_planks" for wood in WOODS],
    "minecraft:stone_crafting_materials": ["minecraft:cobblestone", "minecraft:cobbled_deepslate", "minecraft:blackstone"],
}

# Legacy (pre-flattening) block ids whose "data" value picked a wood type.
LEGACY_VARIANTS = {
    "planks": ["oak_planks", "spruce_planks", "birch_planks", "jungle_planks", "acacia_planks", "dark_oak_planks"],
    "log": ["oak_log", "spruce_log", "birch_log", "jungle_log"],
    "log2": ["acacia_log", "dark_oak_log"],
    "wood": ["oak_wood", "spruce_wood", "birch_wood", "jungle_wood"],
    "wood2": ["acacia_wood", "dark_oak_wood"],
    "stripped_log": ["stripped_oak_log", "stripped_spruce_log", "stripped_birch_log", "stripped_jungle_log"],
    "stripped_log2": ["stripped_acacia_log", "stripped_dark_oak_log"],
    "stripped_wood": ["stripped_oak_wood", "stripped_spruce_wood", "stripped_birch_wood", "stripped_jungle_wood"],
    "stripped_wood2": ["stripped_acacia_wood", "stripped_dark_oak_wood"],
    "boat": ["oak_boat", "spruce_boat", "birch_boat", "jungle_boat", "acacia_boat", "dark_oak_boat"],
    "stone": ["stone", "granite", "polished_granite", "diorite", "polished_diorite", "andesite", "polished_andesite"],
    "sand": ["sand", "red_sand"],
    "sandstone": ["sandstone", "chiseled_sandstone", "cut_sandstone"],
    "stonebrick": ["stone_bricks", "mossy_stone_bricks", "cracked_stone_bricks", "chiseled_stone_bricks"],
    "prismarine": ["prismarine", "dark_prismarine", "prismarine_bricks"],
    # Bedrock dye aux values, measured from the packed recipes themselves:
    # 0..15 are the original damage values, 16..19 the later component aliases
    # for black, brown, blue and white.
    "dye": ["black_dye", "red_dye", "green_dye", "brown_dye", "blue_dye", "purple_dye", "cyan_dye",
            "light_gray_dye", "gray_dye", "pink_dye", "lime_dye", "yellow_dye", "light_blue_dye",
            "magenta_dye", "orange_dye", "white_dye", "black_dye", "brown_dye", "blue_dye", "white_dye"],
}
# Legacy block aux values for the sixteen dye colors, in Bedrock order
# (white wool is data 0, black stained clay is data 15).
COLOR_AUX_ORDER = ("white", "orange", "magenta", "light_blue", "yellow", "lime", "pink", "gray",
                   "light_gray", "cyan", "purple", "blue", "brown", "green", "red", "black")
for _family, _suffix in (("wool", "wool"), ("carpet", "carpet"), ("concrete_powder", "concrete_powder"),
                         ("stained_hardened_clay", "terracotta"), ("stained_glass", "stained_glass"),
                         ("stained_glass_pane", "stained_glass_pane")):
    LEGACY_VARIANTS[_family] = [f"{color}_{_suffix}" for color in COLOR_AUX_ORDER]
# Legacy ids that simply changed name (no variant dimension).
LEGACY_ALIASES = {"hardened_clay": "minecraft:terracotta"}
# Bare legacy ids (no data) meant "any of the family", like today's tags.
LEGACY_FAMILIES = {
    "planks": tuple(f"minecraft:{wood}_planks" for wood in WOODS),
    "log": tuple(f"minecraft:{name}" for name in LEGACY_VARIANTS["log"] + LEGACY_VARIANTS["log2"]),
    "wood": tuple(f"minecraft:{name}" for name in LEGACY_VARIANTS["wood"] + LEGACY_VARIANTS["wood2"]),
    "stripped_log": tuple(f"minecraft:{name}" for name in LEGACY_VARIANTS["stripped_log"] + LEGACY_VARIANTS["stripped_log2"]),
    "stripped_wood": tuple(f"minecraft:{name}" for name in LEGACY_VARIANTS["stripped_wood"] + LEGACY_VARIANTS["stripped_wood2"]),
}


def identifier(value):
    if not isinstance(value, str):
        raise ValueError("Expected an item/tag identifier")
    value = value if ":" in value else "minecraft:" + value
    if len(value) > 128 or not ID.fullmatch(value) or "/" in value or "." in value or "-" in value:
        raise ValueError("Unsupported identifier")
    return value


def legacy_short(item):
    return item[len("minecraft:"):] if item.startswith("minecraft:") else item


def resolve_legacy(item, data):
    """Modern item name(s) for a legacy id, with or without a variant number."""
    short = legacy_short(item)
    if data is not None:
        if data == 0 and short in LEGACY_ALIASES:
            return (LEGACY_ALIASES[short],)
        variants = LEGACY_VARIANTS.get(short)
        if variants is None:
            raise ValueError(f"Unsupported legacy variant: {item} data {data}")
        # Log-like families encode the axis in the upper bits (data 12 is the
        # spruce log rotated), so only the low bits pick the wood type.
        if short in ("log", "wood", "stripped_log", "stripped_wood") and len(variants) == 4:
            return (f"minecraft:{variants[data & 3]}",)
        if short in ("log2", "wood2", "stripped_log2", "stripped_wood2") and len(variants) == 2:
            return (f"minecraft:{variants[data & 1]}",)
        if not 0 <= data < len(variants):
            raise ValueError(f"Unsupported legacy variant: {item} data {data}")
        return (f"minecraft:{variants[data]}",)
    if short in LEGACY_ALIASES:
        return (LEGACY_ALIASES[short],)
    if short in LEGACY_FAMILIES:
        return LEGACY_FAMILIES[short]
    return (identifier(item),)


def variant_number(spec):
    data = spec.get("data")
    if data is None:
        return None
    if type(data) is not int or not 0 <= data <= 31:
        raise ValueError("Variant data must be an integer 0..31")
    return data


def jsonc(text):
    # Remove comments only outside strings; preserve URLs and escaped quotes.
    token = re.compile(r'"(?:\\.|[^"\\])*"|//[^\r\n]*|/\*[\s\S]*?\*/')
    return json.loads(token.sub(lambda m: m[0] if m[0].startswith('"') else " ", text))


def quantity(value):
    if type(value) is not int or not 1 <= value <= 64:
        raise ValueError("Quantity must be an integer 1..64")
    return value


def ingredient(spec, tags):
    if not isinstance(spec, dict) or set(spec) - {"item", "tag", "count", "data"} or ("item" in spec) == ("tag" in spec):
        raise ValueError("Unsupported ingredient metadata or descriptor")
    count = quantity(spec.get("count", 1))
    if "item" in spec:
        return count, resolve_legacy(identifier(spec["item"]), variant_number(spec))
    if "data" in spec:
        raise ValueError("Variant data is not supported on tag ingredients")
    tag = identifier(spec["tag"])
    choices = tags.get(tag)
    if not isinstance(choices, list) or not 1 <= len(choices) <= 16:
        raise ValueError(f"Unresolved or oversized ingredient tag: {tag}")
    choices = tuple(dict.fromkeys(identifier(item) for item in choices))
    return count, choices


def parse_recipe(document, tags):
    if not isinstance(document, dict):
        raise ValueError("Recipe document must be an object")
    kinds = [kind for kind in ("minecraft:recipe_shaped", "minecraft:recipe_shapeless") if kind in document]
    if len(kinds) != 1:
        raise ValueError("Only shaped/shapeless crafting recipes are supported")
    kind = kinds[0]
    recipe = document[kind]
    if not isinstance(recipe, dict) or recipe.get("tags") != ["crafting_table"]:
        raise ValueError("Recipe requires an unsupported workstation or workstation combination")
    # Recipes consuming tools/containers must not silently discard return items.
    # "group" is cosmetic (creative-inventory grouping) and carries no gameplay data.
    if set(recipe) - {"description", "tags", "pattern", "key", "ingredients", "result", "priority", "assume_symmetry", "unlock", "group"}:
        raise ValueError("Unsupported recipe fields")
    result = recipe.get("result")
    if isinstance(result, list) and len(result) == 1:
        result = result[0]
    if not isinstance(result, dict) or set(result) - {"item", "count", "data"}:
        raise ValueError("Unsupported output metadata or multiple results")
    resolved = resolve_legacy(identifier(result.get("item")), variant_number(result))
    if len(resolved) != 1:
        raise ValueError("Ambiguous legacy output without a variant number")
    output = resolved[0]
    output_count = quantity(result.get("count", 1))
    groups = Counter()
    if kind.endswith("recipe_shaped"):
        pattern, key = recipe.get("pattern"), recipe.get("key")
        if not isinstance(pattern, list) or not 1 <= len(pattern) <= 3 or any(not isinstance(row, str) or not 1 <= len(row) <= 3 for row in pattern) or len({len(row) for row in pattern}) != 1 or not isinstance(key, dict):
            raise ValueError("Invalid crafting pattern")
        counts = Counter("".join(pattern).replace(" ", ""))
        if set(counts) != set(key):
            raise ValueError("Pattern and ingredient keys differ")
        for char, instances in counts.items():
            count, alternatives = ingredient(key[char], tags)
            groups[alternatives] += count * instances
    else:
        ingredients = recipe.get("ingredients")
        if not isinstance(ingredients, list) or not 1 <= len(ingredients) <= 9:
            raise ValueError("Expected 1..9 ingredients")
        for entry in ingredients:
            count, alternatives = ingredient(entry, tags)
            groups[alternatives] += count
    if not groups or sum(groups.values()) > 9:
        raise ValueError("Recipe does not fit a crafting grid")
    for alternatives in groups:
        if any(item.endswith(("_bucket", "_bottle")) or item == "minecraft:bucket" for item in alternatives):
            raise ValueError("Ingredient container returns require native dependency support")
    if any(output in alternatives for alternatives in groups):
        raise ValueError("Self-dependent recipe")
    priority = recipe.get("priority", 0)
    if type(priority) is not int:
        raise ValueError("Invalid recipe priority")
    return output, output_count, sorted((count, choices) for choices, count in groups.items()), priority, "unlock" in recipe


def read_brarchive(path):
    """Read a packed Bedrock archive: {entry name: raw bytes}.

    Layout: 16-byte header (entry count u32 at +8, version u32 at +12), then
    256-byte directory records (name length byte, name, offset/size u32 pair in
    the last 8 bytes), then the concatenated entry payloads the offsets are
    relative to. Payloads are stored uncompressed.
    """
    data = Path(path).read_bytes()
    if len(data) < 16:
        raise ValueError("Brarchive is too small")
    count, version = struct.unpack_from("<II", data, 8)
    if version != 1 or count > 100000 or 16 + count * 256 > len(data):
        raise ValueError("Unsupported or corrupt brarchive directory")
    base = 16 + count * 256
    entries = {}
    for index in range(count):
        record = 16 + index * 256
        name_length = data[record]
        if not 1 <= name_length <= 200:
            raise ValueError("Corrupt brarchive entry name")
        name = data[record + 1:record + 1 + name_length].decode("ascii")
        offset, size = struct.unpack_from("<II", data, record + 248)
        if base + offset + size > len(data):
            raise ValueError("Brarchive entry extends past the archive")
        entries[name] = data[base + offset:base + offset + size]
    return entries


def _pack_documents(pack):
    """{entry name: (text, origin)} for one behavior pack, packed or loose."""
    documents = {}
    archive = pack / "__brarchive" / "recipes.brarchive"
    if archive.is_file():
        for name, payload in read_brarchive(archive).items():
            documents[name] = (payload.decode("utf-8-sig"), f"{pack.name}/__brarchive/recipes.brarchive:{name}")
    recipes = pack / "recipes"
    if recipes.is_dir():
        for file in sorted(recipes.rglob("*.json")):
            if file.stat().st_size > 256 * 1024:
                continue
            documents[f"recipes/{file.relative_to(recipes).as_posix()}"] = (
                file.read_text(encoding="utf-8-sig"), f"{pack.name}/recipes/{file.relative_to(recipes).as_posix()}")
    return documents


def pack_layers(root):
    """Behavior packs under root in application order (base, then versioned)."""
    root = Path(root)
    if (root / "__brarchive" / "recipes.brarchive").is_file() or (root / "recipes").is_dir():
        return [root]
    subdirs = [entry for entry in root.iterdir() if entry.is_dir()]
    vanilla = [entry for entry in subdirs if entry.name == "vanilla"]

    def version_of(entry):
        match = re.fullmatch(r"vanilla_(\d+(?:\.\d+)*)", entry.name)
        return tuple(int(part) for part in match.group(1).split(".")) if match else None

    versioned = sorted((entry for entry in subdirs if version_of(entry) is not None), key=version_of)
    packs = vanilla + versioned
    if not packs:
        packs = sorted(subdirs)
    return [pack for pack in packs
            if (pack / "__brarchive" / "recipes.brarchive").is_file() or (pack / "recipes").is_dir()]


def import_documents(documents, tags=None, source=""):
    """documents: iterable of (origin label, JSON text). One recipe per output."""
    mapping = dict(DEFAULT_TAGS)
    if tags:
        for tag, choices in tags.items():
            mapping[identifier(tag)] = choices
    selected, origins = {}, {}
    report = {"imported_outputs": 0, "skipped": [], "alternative_recipes": [], "unlock_recipes": [], "source": source}
    for origin, text in documents:
        try:
            output, count, groups, priority, unlock = parse_recipe(jsonc(text), mapping)
            candidate = (priority, sum(g[0] for g in groups), origin, count, groups)
            if output in selected:
                report["alternative_recipes"].append({"output": output, "file": origin, "policy": "one deterministic recipe per output: priority, ingredient count, path"})
            if output not in selected or candidate[:3] < selected[output][:3]:
                selected[output] = candidate
                origins[output] = origin
            if unlock:
                report["unlock_recipes"].append(origin)
        except (OSError, ValueError, TypeError, KeyError) as error:
            report["skipped"].append({"file": origin, "reason": str(error)})
    if not selected or len(selected) > MAX_OUTPUTS:
        raise ValueError(f"Expected 1..{MAX_OUTPUTS} supported output recipes")
    lines = ["BARITONE_RECIPES 1"]
    quote = lambda value: '"' + value + '"'  # Validated identifiers contain no quotes/backslashes.
    for output, (_, _, _, count, groups) in sorted(selected.items()):
        fields = [quote(output), str(count), str(len(groups))]
        for amount, alternatives in groups:
            fields += [str(amount), str(len(alternatives)), *(quote(item) for item in alternatives)]
        lines.append(" ".join(fields))
    report["imported_outputs"] = len(selected)
    report["selected_recipes"] = origins
    report["limits"] = "Planning descriptions only. Alternative recipes use one selected variant; dependency cycles are refused by the planner. Unlocks and server recipes are checked during native crafting."
    return "\n".join(lines) + "\n", report


def import_directory(directory, tags=None):
    directory = Path(directory)
    files = sorted(directory.rglob("*.json"))
    if len(files) > 10000:
        raise ValueError("Recipe directory exceeds 10000 files")
    documents = []
    for file in files:
        origin = str(file.relative_to(directory))
        try:
            if file.is_symlink() or file.stat().st_size > 256 * 1024:
                raise ValueError("Recipe file is linked or exceeds 256 KiB")
            documents.append((origin, file.read_text(encoding="utf-8-sig")))
        except (OSError, ValueError) as error:
            documents.append((origin, f'{{"error": {json.dumps(str(error))}}}'))
    return import_documents(documents, tags, str(directory.resolve()))


def import_packed(root, tags=None):
    """Import a .brarchive file, one behavior pack, or a whole behavior_packs folder."""
    root = Path(root)
    if root.is_file():
        if root.suffix != ".brarchive":
            raise ValueError("Packed input must be a .brarchive file or a folder")
        documents = [(f"{root.name}:{name}", payload.decode("utf-8-sig"))
                     for name, payload in sorted(read_brarchive(root).items())]
        layers = [root.name]
    else:
        merged = {}
        layers = []
        for pack in pack_layers(root):
            layers.append(pack.name)
            merged.update(_pack_documents(pack))  # later layers replace whole files
        documents = [(origin, text) for text, origin in merged.values()]
    catalog, report = import_documents(documents, tags, str(root.resolve()))
    report["packed"] = True
    report["layers"] = layers
    return catalog, report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="A .brarchive file, a behavior pack, a behavior_packs folder, or a loose recipes directory")
    parser.add_argument("output", type=Path)
    parser.add_argument("--tags", type=Path, help="Explicit JSON mapping from ingredient tags to exact item IDs")
    args = parser.parse_args()
    packed = args.directory.is_file() or bool(pack_layers(args.directory)) if args.directory.is_dir() else args.directory.is_file()
    if not args.directory.exists():
        parser.error("Choose a local recipes.brarchive, behavior pack(s), or recipes directory matching your game")
    report_path = args.output.with_suffix(args.output.suffix + ".report.json")
    if args.output.exists() or report_path.exists():
        parser.error("Choose new output/report paths; existing files are preserved")
    try:
        tags = json.loads(args.tags.read_text(encoding="utf-8-sig")) if args.tags else None
        if tags is not None and not isinstance(tags, dict):
            raise ValueError("Tags file must be an object")
        if packed:
            catalog, report = import_packed(args.directory, tags)
        else:
            catalog, report = import_directory(args.directory, tags)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("x", encoding="utf-8", newline="\n") as file:
            file.write(catalog)
        with report_path.open("x", encoding="utf-8") as file:
            json.dump(report, file, indent=2)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f"Imported {report['imported_outputs']} outputs; skipped {len(report['skipped'])} files. Report: {report_path}")
    print(f'In Minecraft: #recipe import "{args.output.resolve()}"')


if __name__ == "__main__":
    main()
