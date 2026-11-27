"""Drift tests: contract/ha_contract.json vs firmware sources (and the HA integration, if present).

The JSON is the single source of truth. Each parser below extracts one fact set from the
C++/YAML text with regex; each diff function returns human-readable mismatches (empty = OK).
"""
import json
import os
import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
CONTRACT_PATH = REPO_ROOT / "contract" / "ha_contract.json"
COMMON_YAML = REPO_ROOT / "yaml" / "services" / "common.yaml"
CORE = REPO_ROOT / "components" / "openhvac_core"
TELEMETRY_H = CORE / "modules" / "telemetry" / "telemetry_dispatcher.h"
TELEMETRY_CPP = CORE / "modules" / "telemetry" / "telemetry_dispatcher.cpp"
EVENTS_H = CORE / "modules" / "events" / "openhvac_events.h"
EVENTS_CPP = CORE / "modules" / "events" / "event_dispatcher.cpp"
CONFIG_H = CORE / "openhvac_config.h"


def _read(path):
    return Path(path).read_text(encoding="utf-8")


def _set_diff(what, contract_items, fw_items):
    """Symmetric difference as readable lines."""
    out = [f"{what}: '{i}' is in firmware but missing from contract" for i in sorted(set(fw_items) - set(contract_items))]
    out += [f"{what}: '{i}' is in contract but not in firmware" for i in sorted(set(contract_items) - set(fw_items))]
    return out


# ---------------------------------------------------------------------------
# Parsers
# ---------------------------------------------------------------------------

def parse_services(yaml_text):
    """{service: {"variables": {name: type}, "supports_response": str?}} from the api: services: block."""
    m = re.search(r"^api:\n(.*?)(?=^\S)", yaml_text, re.DOTALL | re.MULTILINE)
    block = m.group(1) if m else ""
    out = {}
    # Each service entry starts at a 4-space "- service: name" line.
    for sm in re.finditer(r"^    - service: (\w+)\n(.*?)(?=^    - service: |\Z)", block, re.DOTALL | re.MULTILINE):
        name, body = sm.group(1), sm.group(2)
        svc = {"variables": {}}
        resp = re.search(r"^      supports_response: (\w+)", body, re.MULTILINE)
        if resp:
            svc["supports_response"] = resp.group(1)
        vm = re.search(r"^      variables:\n((?:        \w+: \w+\n)+)", body, re.MULTILINE)
        if vm:
            svc["variables"] = dict(re.findall(r"^        (\w+): (\w+)$", vm.group(1), re.MULTILINE))
        out[name] = svc
    return out


def _if_block_keys(body, extract):
    """Split put()-lines in a function body into (all_keys, conditional_keys).

    A put is conditional when it sits inside an `if (...) {` block: we track the indent of
    the opening line and close the block at the first line that is `}` at that indent.
    """
    keys, cond, if_indent = [], [], None
    for line in body.splitlines():
        indent = len(line) - len(line.lstrip())
        if if_indent is not None and line.strip().startswith("}") and indent == if_indent:
            if_indent = None
            continue
        if if_indent is None and re.match(r"\s*if \(.*\) \{\s*$", line):
            if_indent = indent
            continue
        m = extract(line)
        if m:
            keys.append(m)
            if if_indent is not None:
                cond.append(m)
    return keys, cond


def parse_telemetry(header_text):
    """{subpath: (keys, conditional)} using populate_response's subpath -> Slice map + each serialize()."""
    subpath_to_struct = dict(re.findall(r'subpath == "(\w+)"\) \{.*?(\w+Slice)::capture', header_text, re.DOTALL))
    out = {}
    for struct in set(subpath_to_struct.values()):
        m = re.search(r"struct %s \{.*?void serialize\(W &w\) const \{\n(.*?)\n  \}\n" % struct, header_text, re.DOTALL)
        body = m.group(1) if m else ""
        out[struct] = _if_block_keys(body, lambda l: (re.search(r'w\.put\("(\w+)"', l) or [None, None])[1])
    return {sub: out.get(struct, ([], [])) for sub, struct in subpath_to_struct.items()}


def parse_event_keys_map(events_h):
    """{CONSTANT: "wire_string"} from the event_keys namespace."""
    ns = re.search(r"namespace event_keys \{(.*?)\}", events_h, re.DOTALL).group(1)
    return dict(re.findall(r'(\w+)\s*=\s*"(\w+)";', ns))


def parse_event_type_strings(events_h):
    """{ENUM_NAME: "wire_string"} from openhvac_event_type_to_str()."""
    return dict(re.findall(r'OpenHvacEventType::(\w+):\s*return "(\w+)";', events_h))


def parse_event_payloads(events_h):
    """{PayloadStruct: (keys, conditional)} from the StaticEventPayload populate_event_payload overloads."""
    consts = parse_event_keys_map(events_h)
    out = {}
    pat = r"inline void populate_event_payload\(const (\w+) &e, StaticEventPayload<N> &data\) \{\n(.*?)\n\}\n"
    for struct, body in re.findall(pat, events_h, re.DOTALL):
        def extract(line):
            m = re.search(r"data\.put\(event_keys::(\w+)", line)
            return consts[m.group(1)] if m else None
        out[struct] = _if_block_keys(body, extract)
    return out


def parse_emitted_events(events_cpp):
    """{ENUM_NAME: PayloadStruct}: each emit(OpenHvacEventType::X, ...) paired with the last `const XEvent &` seen."""
    out, last = {}, None
    for m in re.finditer(r"const (\w+Event) &|\bemit\(([^;]*?)\);", events_cpp, re.DOTALL):
        if m.group(1):
            last = m.group(1)
        else:
            for enum in re.findall(r"OpenHvacEventType::(\w+)", m.group(2)):
                out[enum] = last
    return out


def parse_event_names(events_h):
    """(HA_EVENT_PREFIX, HA_OPENHVAC_EVENT_TAG, HA_OPENHVAC_EVENT_NAME) literals."""
    return tuple(re.search(n + r'\s*=\s*"([^"]+)"', events_h).group(1)
                 for n in ("HA_EVENT_PREFIX", "HA_OPENHVAC_EVENT_TAG", "HA_OPENHVAC_EVENT_NAME"))


def parse_contract_version(config_h):
    """HA_CONTRACT_VERSION integer constant."""
    return int(re.search(r"HA_CONTRACT_VERSION\s*=\s*(\d+)", config_h).group(1))


# ---------------------------------------------------------------------------
# Diffs (empty list = in sync)
# ---------------------------------------------------------------------------

def diff_services(contract, yaml_text):
    fw = parse_services(yaml_text)
    out = _set_diff("service", contract["services"], fw)
    for name in sorted(set(fw) & set(contract["services"])):
        c = contract["services"][name]
        if c.get("variables", {}) != fw[name]["variables"]:
            out.append(f"service {name}: variables differ: contract={c.get('variables', {})} firmware={fw[name]['variables']}")
        if c.get("supports_response") != fw[name].get("supports_response"):
            out.append(f"service {name}: supports_response differs: contract={c.get('supports_response')} "
                       f"firmware={fw[name].get('supports_response')}")
    return out


def diff_telemetry(contract, header_text):
    fw = parse_telemetry(header_text)
    out = _set_diff("telemetry subpath", contract["telemetry"], fw)
    for sub in sorted(set(fw) & set(contract["telemetry"])):
        keys, cond = fw[sub]
        c = contract["telemetry"][sub]
        out += _set_diff(f"telemetry[{sub}] key", c["keys"], keys)
        out += _set_diff(f"telemetry[{sub}] conditional key", c["conditional"], cond)
        out += [f"telemetry[{sub}]: conditional '{k}' is not listed in keys" for k in c["conditional"] if k not in c["keys"]]
    return out


def diff_events(contract, events_h, events_cpp):
    ev = contract["events"]
    prefix, tag, full = parse_event_names(events_h)
    out = []
    if prefix + tag != full or ev["ha_event_name"] != full:
        out.append(f"event name: contract={ev['ha_event_name']} firmware prefix+tag={prefix + tag} full={full}")
    emitted = parse_emitted_events(events_cpp)
    wire = parse_event_type_strings(events_h)
    payloads = parse_event_payloads(events_h)
    fw = {wire[e]: payloads.get(s, ([], [])) for e, s in emitted.items() if e in wire}
    out += [f"event type: enum {e} is emitted but has no string in openhvac_event_type_to_str" for e in emitted if e not in wire]
    out += _set_diff("event type", ev["types"], fw)
    common = ["mac", "event"]
    if sorted(ev["common_keys"]) != sorted(common):
        out.append(f"event common_keys: contract={ev['common_keys']} firmware={common}")
    for t in sorted(set(fw) & set(ev["types"])):
        keys, cond = fw[t]
        c = ev["types"][t]
        out += _set_diff(f"event[{t}] key", c["keys"], keys)
        out += _set_diff(f"event[{t}] conditional key", c["conditional"], cond)
    return out


# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

class TestHaContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.contract = json.loads(_read(CONTRACT_PATH))

    def test_services_match_common_yaml(self):
        self.assertEqual(diff_services(self.contract, _read(COMMON_YAML)), [])

    def test_telemetry_keys_match_serializers(self):
        self.assertEqual(diff_telemetry(self.contract, _read(TELEMETRY_H)), [])

    def test_events_match_firmware(self):
        self.assertEqual(diff_events(self.contract, _read(EVENTS_H), _read(EVENTS_CPP)), [])

    def test_event_payload_capacity_covers_every_event(self):
        """mac + event + every documented key must fit the static payload (put() silently drops overflow)."""
        events_h = _read(EVENTS_H)
        default = int(re.search(r"struct EventPayloadCapacity \{\s*static constexpr size_t value = (\d+);", events_h).group(1))
        special = {k: int(v) for k, v in re.findall(
            r"struct EventPayloadCapacity<(\w+)> \{\s*static constexpr size_t value = (\d+);", events_h)}
        for struct, (keys, _cond) in parse_event_payloads(events_h).items():
            capacity = special.get(struct, default)
            self.assertLessEqual(2 + len(keys), capacity, f"{struct}: {2 + len(keys)} entries exceed payload capacity {capacity}")
        # firmware_changed fits the default capacity (8): recipe_cleared is its own event now
        self.assertIsNone(special.get("FirmwareChangedEvent"))

    def test_firmware_changed_and_history_carry_the_build_sha(self):
        self.assertIn("from_sha", self.contract["events"]["types"]["firmware_changed"]["keys"])
        for key in ("prev_sha", "changed_from_sha"):
            self.assertIn(key, self.contract["telemetry"]["history"]["keys"])
            self.assertIn(key, self.contract["telemetry"]["history"]["conditional"])

    def test_contract_version_matches_cpp_constant(self):
        self.assertEqual(self.contract["contract_version"], parse_contract_version(_read(CONFIG_H)))

    def test_static_slice_reports_contract_version(self):
        self.assertIn("contract_version", self.contract["telemetry"]["static"]["keys"])
        self.assertIn("HA_CONTRACT_VERSION", _read(TELEMETRY_CPP))

    # -- the checks must actually catch drift ---------------------------------

    def test_detects_renamed_service(self):
        drifted = _read(COMMON_YAML).replace("- service: set_verbose_debug", "- service: set_verbose_dbg")
        self.assertTrue(any("set_verbose" in d for d in diff_services(self.contract, drifted)))

    def test_detects_changed_variable_type(self):
        drifted = _read(COMMON_YAML).replace("        enable: bool", "        enable: int")
        self.assertTrue(any("variables differ" in d for d in diff_services(self.contract, drifted)))

    def test_detects_new_telemetry_key(self):
        drifted = _read(TELEMETRY_H).replace('w.put("brand", this->brand);', 'w.put("brand", this->brand);\n    w.put("zzz_new", 1);')
        self.assertTrue(any("zzz_new" in d for d in diff_telemetry(self.contract, drifted)))

    def test_detects_new_event_key(self):
        drifted = _read(EVENTS_H).replace("data.put(event_keys::SLOT, (!e.active_slot", "data.put(event_keys::MAC, 1);\n  data.put(event_keys::SLOT, (!e.active_slot", 1)
        self.assertTrue(any("event[flash_stability_sealed]" in d for d in diff_events(self.contract, drifted, _read(EVENTS_CPP))))


class TestHaIntegration(unittest.TestCase):
    """Cross-check against the sibling Home Assistant repo (skipped when it is not checked out)."""

    @classmethod
    def setUpClass(cls):
        env = os.environ.get("OPENHVAC_HA_REPO")
        root = Path(env) if env else REPO_ROOT.parent / "ha-openhvac"
        cls.pkg = root / "custom_components" / "linkerlabs"
        if not cls.pkg.is_dir():
            raise unittest.SkipTest(f"HA repo not found at {root} (set OPENHVAC_HA_REPO to override); HA-side contract checks skipped")
        cls.contract = json.loads(_read(CONTRACT_PATH))

    def test_service_suffixes_exist_in_contract(self):
        suffixes = re.findall(r'^SERVICE_SUFFIX_\w+\s*(?::[^=]+)?=\s*"(\w+)"', _read(self.pkg / "const.py"), re.MULTILINE)
        self.assertTrue(suffixes, "no SERVICE_SUFFIX_* found in HA const.py")
        missing = [s for s in suffixes if s not in self.contract["services"]]
        self.assertEqual(missing, [], f"HA calls services the contract does not define: {missing}")

    def test_recipe_keys_exist_in_slices(self):
        src = _read(self.pkg / "core" / "hvac_recipes.py")
        body = re.search(r"def parse_active_recipe\(.*?(?=\n\ndef |\n# ---)", src, re.DOTALL).group(0)
        keys = set(re.findall(r't\.get\("(\w+)"\)', body))
        self.assertTrue(keys >= {"recipe_src", "uart_cfg", "recipe_ovr", "recipe", "baud"}, f"unexpected keys parsed: {keys}")
        for sub in ("live", "bus"):  # recipe state is polled from "live"; "bus" is the granular view
            missing = sorted(k for k in keys if k not in self.contract["telemetry"][sub]["keys"])
            self.assertEqual(missing, [], f"HA reads {missing} from '{sub}' telemetry but the contract lacks them")
        self.assertIn("recipe_caps", self.contract["telemetry"]["static"]["keys"])


if __name__ == "__main__":
    unittest.main()
