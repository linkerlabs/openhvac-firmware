"""Drift tests: contract/ha_contract.json vs firmware sources (and the HA integration, if present).

The JSON is the single source of truth. Each parser below extracts one fact set from the
C++/YAML text with regex; each diff function returns human-readable mismatches (empty = OK).
"""
import json
import os
import re
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
CONTRACT_PATH = REPO_ROOT / "contract" / "ha_contract.json"
COMMON_YAML = REPO_ROOT / "yaml" / "services" / "common.yaml"
CORE = REPO_ROOT / "components" / "openhvac_core"
TELEMETRY_H = CORE / "modules" / "telemetry" / "telemetry_dispatcher.h"
FIELD_GROUPS_H = CORE / "modules" / "telemetry" / "field_groups.h"
DEVICE_BOOT_H = CORE / "modules" / "telemetry" / "device_boot.h"
KV_PAYLOAD_H = CORE / "modules" / "events" / "kv_payload.h"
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
    `extract(line)` returns the keys the line puts: plain names, or (name, True) for a key that is conditional inside a
    field group it calls.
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
        for item in extract(line):
            key, intrinsic = item if isinstance(item, tuple) else (item, False)
            keys.append(key)
            if if_indent is not None or intrinsic:
                cond.append(key)
    return keys, cond


def parse_field_groups(groups_h):
    """{write_x: (keys, conditional)} from the shared field writers (modules/telemetry/field_groups.h)."""
    out = {}
    for name, body in re.findall(r"inline void (write_\w+)\([^)]*\) \{\n(.*?)\n\}\n", groups_h, re.DOTALL):
        out[name] = _if_block_keys(body, lambda l: re.findall(r'\bw\.put(?:_ref)?\("(\w+)"', l))
    return out


def _writer_extract(groups, put_pattern, key_of=lambda k: k):
    """Line extractor: direct puts (`put_pattern`) plus the keys of every field group the line calls."""
    def extract(line):
        out = []
        for g in re.findall(r"\b(write_\w+)\(", line):
            keys, cond = groups.get(g, ([], []))
            out += [(k, k in cond) for k in keys]
        m = re.search(put_pattern, line)
        if m:
            out.append(key_of(m.group(1)))
        return out
    return extract


def parse_telemetry(header_text, groups_text=None):
    """{subpath: (keys, conditional)} using populate_response's subpath -> Slice map + each serialize()."""
    groups = parse_field_groups(_read(FIELD_GROUPS_H) if groups_text is None else groups_text)
    subpath_to_struct = dict(re.findall(r'subpath == "(\w+)"\) \{.*?(\w+Slice)::capture', header_text, re.DOTALL))
    out = {}
    for struct in set(subpath_to_struct.values()):
        m = re.search(r"struct %s \{.*?void serialize\(W &w\) const \{\n(.*?)\n  \}\n" % struct, header_text, re.DOTALL)
        body = m.group(1) if m else ""
        out[struct] = _if_block_keys(body, _writer_extract(groups, r'\bw\.put\("(\w+)"'))
    return {sub: out.get(struct, ([], [])) for sub, struct in subpath_to_struct.items()}


def parse_event_keys_map(events_h):
    """{CONSTANT: "wire_string"} from the event_keys namespace."""
    ns = re.search(r"namespace event_keys \{(.*?)\}", events_h, re.DOTALL).group(1)
    return dict(re.findall(r'(\w+)\s*=\s*"(\w+)";', ns))


def parse_event_type_strings(events_h):
    """{ENUM_NAME: "wire_string"} from openhvac_event_type_to_str()."""
    return dict(re.findall(r'OpenHvacEventType::(\w+):\s*return "(\w+)";', events_h))


def parse_event_payloads(events_h):
    """{PayloadStruct: (keys, conditional)} from the populate_event_payload overloads (EventPayload sink)."""
    consts = parse_event_keys_map(events_h)
    groups = parse_field_groups(_read(FIELD_GROUPS_H))
    out = {}
    pat = r"inline void populate_event_payload\(const (\w+) &e, EventPayload &data\) \{\n(.*?)\n\}\n"
    for struct, body in re.findall(pat, events_h, re.DOTALL):
        out[struct] = _if_block_keys(body, _writer_extract(groups, r"data\.put\(event_keys::(\w+)", lambda k: consts[k]))
    return out


def parse_device_boot(device_boot_h, groups_h=None):
    """(keys, conditional) of the device_boot event from write_device_boot() (mac and event are the common keys)."""
    groups = parse_field_groups(_read(FIELD_GROUPS_H) if groups_h is None else groups_h)
    m = re.search(r"inline void write_device_boot\([^)]*\) \{\n(.*?)\n\}\n", device_boot_h, re.DOTALL)
    body = m.group(1) if m else ""
    keys, cond = _if_block_keys(body, _writer_extract(groups, r'\bw\.put\("(\w+)"'))
    return keys, cond


def parse_emitted_events(events_cpp):
    """{ENUM_NAME: PayloadStruct}: each emit(OpenHvacEventType::X, ...) paired with the last `const XEvent &` seen, plus each
    latched event delivered by flush_latch(<latch>, OpenHvacEventType::X, [..](const XEvent &e) {...})."""
    out, last = {}, None
    for m in re.finditer(r"const (\w+Event) &|\bemit\(([^;]*?)\);", events_cpp, re.DOTALL):
        if m.group(1):
            last = m.group(1)
        else:
            for enum in re.findall(r"OpenHvacEventType::(\w+)", m.group(2)):
                out[enum] = last
    for m in re.finditer(r"\bflush_latch\(\s*[^,]+,\s*OpenHvacEventType::(\w+),\s*\[[^\]]*\]\s*\(const (\w+Event)\s*&", events_cpp):
        out[m.group(1)] = m.group(2)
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


def diff_events(contract, events_h, events_cpp, device_boot_h=None):
    ev = contract["events"]
    prefix, tag, full = parse_event_names(events_h)
    out = []
    if prefix + tag != full or ev["ha_event_name"] != full:
        out.append(f"event name: contract={ev['ha_event_name']} firmware prefix+tag={prefix + tag} full={full}")
    emitted = parse_emitted_events(events_cpp)
    wire = parse_event_type_strings(events_h)
    payloads = parse_event_payloads(events_h)
    # device_boot is written by the provider (write_device_boot), not by a populate_event_payload overload
    if "OpenHvacEventType::DEVICE_BOOT" in events_cpp:
        emitted["DEVICE_BOOT"] = "__device_boot__"
        payloads["__device_boot__"] = parse_device_boot(_read(DEVICE_BOOT_H) if device_boot_h is None else device_boot_h)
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
# Enumerated values ("values" lists)
# ---------------------------------------------------------------------------
# The contract lists every value an enumerated string key can carry, per event and per telemetry slice, so the Home
# Assistant side can map them (labels, translations, "unknown value" handling) without reading firmware. The firmware
# keeps those strings as literals in a handful of producer functions. The drift test below reads those functions from
# the C++ text and fails when a literal is missing from the contract list.
#
# Why text extraction and not an exported C++ table: the producers are scattered (switch statements, struct defaults,
# assignments on three modules) and a table would have to be wired into every one of them to stay honest; extraction
# from a named function body needs no firmware change, and the registry below is checked for staleness (a producer that
# yields nothing fails the test), so a rename cannot silently turn the check off. A second, registry-free net scans all
# firmware sources for literals assigned to the enumerated key names, so a new producer in an unlisted file is caught
# too.

LIFECYCLE = CORE / "modules" / "lifecycle"
OTA_SLOT_MANAGER_CPP = LIFECYCLE / "ota_slot_manager.cpp"
OTA_FAILURE_H = LIFECYCLE / "ota_failure.h"
SYSTEM_LIFECYCLE_CPP = LIFECYCLE / "system_lifecycle.cpp"
SYSTEM_EVALUATOR_CPP = LIFECYCLE / "system_evaluator.cpp"
WIFI_GATE_CPP = LIFECYCLE / "wifi_gate.cpp"
FIRMWARE_HISTORY_CPP = LIFECYCLE / "firmware_history.cpp"
PARTITION_INSPECTOR_H = LIFECYCLE / "partition_inspector.h"
IDENTITY_SNAPSHOT_H = CORE / "modules" / "hardware" / "identity_snapshot.h"
BUS_MONITOR_CPP = CORE / "modules" / "hvac" / "bus_monitor.cpp"
BUS_MONITOR_H = CORE / "modules" / "hvac" / "bus_monitor.h"
POWER_MONITOR_H = CORE / "modules" / "power" / "power_monitor.h"
OPENHVAC_CORE_CPP = CORE / "openhvac_core.cpp"
BOOT_REPORTER_CPP = CORE / "modules" / "lifecycle" / "boot_reporter.cpp"
SETUP_STATE_H = CORE / "modules" / "setup" / "setup_state.h"

_LITERAL = r'"([^"\\]*)"'


def function_body(text, name):
    """Text of the function `name` (from its `{` to the matching `}`), or '' when it is not defined in `text`."""
    for m in re.finditer(r"\b%s\s*\([^;{]*\)\s*(?:const\s*)?\{" % re.escape(name), text):
        depth, i = 0, m.end() - 1
        while i < len(text):
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
                if depth == 0:
                    return text[m.end():i]
            i += 1
    return ""


def fn_literals(path, name, position=None):
    """String literals returned by function `name`; with `position`, only that element of a `{"a", "b"}` return."""
    body = function_body(_read(path), name)
    if position is None:
        # `return "x";` plus the arms of a ternary (`cond ? "x" : "y"`, `cond ? nullptr : "y"`)
        arms = re.findall(r"[?:]\s*" + _LITERAL, body)
        return {v for v in re.findall(r"return\s+" + _LITERAL, body) + arms if v}
    out = set()
    for m in re.finditer(r"return\s*\{([^;]*)\};", body):
        items = re.findall(_LITERAL, m.group(1))
        if len(items) > position:
            out.add(items[position])
    return out


def assigned_literals(path, field_regex):
    """Literals assigned to / default-initialised on a field matching `field_regex` (`x = "lit"` or `x{"lit"}`)."""
    return {v for v in re.findall(r"(?:%s)\s*(?:=|\{)\s*%s" % (field_regex, _LITERAL), _read(path)) if v}


def regex_literals(path, pattern):
    return set(re.findall(pattern, _read(path)))


def wifi_gate_seal_reasons():
    """Wi-Fi gate verdict strings that can seal an image: wifi_gate_allows_commit()'s verdicts, mapped to their wire name."""
    text = _read(WIFI_GATE_CPP)
    names = dict(re.findall(r"case WifiGateVerdict::(\w+):\s*return " + _LITERAL, function_body(text, "wifi_gate_verdict_to_str")))
    commit = set(re.findall(r"WifiGateVerdict::(\w+)", function_body(text, "wifi_gate_allows_commit")))
    return {names[n] for n in commit if n in names}


SLOTS = {"ota_0", "ota_1"}


def producer_registry():
    """{("event"|"telemetry", type_or_slice, key): [callable returning the set of literals the firmware can produce]}."""
    # rollback_reason_for_boot() returns "reset_during_trial" as the arm of a ternary (picked up by fn_literals)
    rollback_all = lambda: (fn_literals(OTA_SLOT_MANAGER_CPP, "qualification_failure_to_rollback_cause")
                            | fn_literals(OTA_SLOT_MANAGER_CPP, "reset_reason_to_rollback_cause")
                            | fn_literals(OTA_SLOT_MANAGER_CPP, "rollback_reason_for_boot"))
    seal = lambda: (assigned_literals(SYSTEM_LIFECYCLE_CPP, "seal_reason_")
                    | regex_literals(SYSTEM_LIFECYCLE_CPP, r'wifi_component_ready \? "(\w+)"')
                    | wifi_gate_seal_reasons())
    gate = lambda: fn_literals(WIFI_GATE_CPP, "wifi_gate_verdict_to_str")
    swap = lambda: (assigned_literals(OTA_SLOT_MANAGER_CPP, "swap_failure_reason_")
                    | fn_literals(OTA_SLOT_MANAGER_CPP, "slot_swap_refusal_reason"))
    bus_state = lambda: fn_literals(BUS_MONITOR_CPP, "bus_state_to_key")
    # BusMonitor::get_link_event(): the reason is the state key, except SYNCED_ACTIVE -> "active" and NOISY_OR_BAUD_FAULT
    # -> "framing_fault" (both assigned literally below), so "synced" and "noisy" are never a reason
    bus_reason = lambda: ((bus_state() - {"synced", "noisy"})
                          | assigned_literals(BUS_MONITOR_CPP, r"disconnect_reason_|\breason")
                          | assigned_literals(BUS_MONITOR_H, "disconnect_reason_"))
    power_rail = lambda: fn_literals(POWER_MONITOR_H, "power_rail_state_to_str")
    power_status = lambda: fn_literals(SYSTEM_EVALUATOR_CPP, "evaluate_power_verdict")
    change_kinds = lambda: fn_literals(FIRMWARE_HISTORY_CPP, "firmware_change_kind_str")
    # recipe_changed.source: the ternary in the core's recipe callback (service / reset) and the brand_switch assignment
    recipe_source = lambda: (assigned_literals(BOOT_REPORTER_CPP, r"evt\.source")
                             | regex_literals(OPENHVAC_CORE_CPP, r'evt\.source = \(.*?\) \? "(\w+)"')
                             | regex_literals(OPENHVAC_CORE_CPP, r'evt\.source = \(.*?\) \? "\w+" : "(\w+)"'))
    trial_extended_reason = lambda: regex_literals(EVENTS_H, r'FixedText<16> reason\{"(wifi_waiting)"\}')
    reset_brief = lambda: fn_literals(SYSTEM_LIFECYCLE_CPP, "reset_reason_text", 0)
    ota_stage = lambda: fn_literals(OTA_FAILURE_H, "classify_ota_error", 0)
    ota_reason = lambda: fn_literals(OTA_FAILURE_H, "classify_ota_error", 1)
    flash_status = lambda: fn_literals(SYSTEM_EVALUATOR_CPP, "evaluate_flash_verdict", 0)
    fail_reason = lambda: (fn_literals(SYSTEM_EVALUATOR_CPP, "evaluate_flash_verdict", 1)
                           | regex_literals(SYSTEM_EVALUATOR_CPP, r': "(ota_rollback_triggered)"') | rollback_all())
    prev_status = lambda: fn_literals(FIRMWARE_HISTORY_CPP, "other_slot_status_str") - {"pending"}
    reject_codes = lambda: regex_literals(PARTITION_INSPECTOR_H, r"REJECT_CODE_\w+\s*=\s*" + _LITERAL)
    recipe_src = lambda: set(re.findall(_LITERAL, function_body(_read(BUS_MONITOR_H), "get_recipe_source")))
    identity = lambda: fn_literals(SYSTEM_EVALUATOR_CPP, "evaluate_identity_verdict")
    identity_source = lambda: fn_literals(IDENTITY_SNAPSHOT_H, "identity_source_name")
    setup_state = lambda: fn_literals(SETUP_STATE_H, "setup_state_name")
    setup_source = lambda: fn_literals(SETUP_STATE_H, "setup_source_name")

    reg = {
        ("event", "ota_rollback", "reason"): [rollback_all],
        ("event", "flash_stability_sealed", "reason"): [seal],
        ("event", "flash_stability_sealed", "wifi_gate"): [gate],
        ("event", "safe_recovery_entered", "reset_reason"): [reset_brief],
        ("event", "slot_swap_refused", "reason"): [swap],
        ("event", "power_fault_triggered", "reason"): [power_rail],
        ("event", "power_fault_cleared", "reason"): [power_rail],
        ("event", "bus_status_changed", "status"): [bus_state],
        ("event", "bus_status_changed", "previous"): [bus_state],
        ("event", "bus_status_changed", "reason"): [bus_reason],
        ("event", "ota_rejected", "reason"): [reject_codes],
        ("event", "device_boot", "kind"): [change_kinds],
        ("event", "device_boot", "reset_reason"): [reset_brief],
        ("event", "device_boot", "recipe_src"): [recipe_src],
        ("event", "device_boot", "bus_status"): [bus_state],
        ("event", "device_boot", "prev_status"): [prev_status],
        ("event", "device_boot", "flash_status"): [flash_status],
        ("event", "device_boot", "seal_reason"): [seal],
        ("event", "device_boot", "wifi_gate"): [gate],
        ("event", "recipe_changed", "source"): [recipe_source],
        ("event", "recipe_changed", "recipe_src"): [recipe_src],
        ("event", "trial_extended", "reason"): [trial_extended_reason],
        ("event", "trial_extended", "wifi_gate"): [gate],
        ("event", "ota_failed", "stage"): [ota_stage],
        ("event", "ota_failed", "reason"): [ota_reason],
        ("telemetry", "static", "identity_status"): [identity],
        ("telemetry", "identity", "identity_status"): [identity],
        ("telemetry", "identity", "identity_source_name"): [identity_source],
        ("event", "device_boot", "identity_status"): [identity],
        ("event", "device_boot", "identity_source_name"): [identity_source],
        ("event", "setup_state_changed", "state"): [setup_state],
        ("event", "setup_state_changed", "source"): [setup_source],
        ("event", "device_boot", "setup_state"): [setup_state],
        ("telemetry", "system", "setup_state"): [setup_state],
        ("telemetry", "static", "reset_reason"): [reset_brief],
        ("telemetry", "system", "reset_reason"): [reset_brief],
        ("telemetry", "live", "bus_status"): [bus_state],
        ("telemetry", "bus", "bus_status"): [bus_state],
        ("telemetry", "live", "power_status"): [power_status],
        ("telemetry", "power", "power_status"): [power_status],
        ("telemetry", "live", "recipe_src"): [recipe_src],
        ("telemetry", "bus", "recipe_src"): [recipe_src],
        ("telemetry", "ota", "flash_status"): [flash_status],
        ("telemetry", "ota", "fail_reason"): [fail_reason],
        ("telemetry", "ota", "seal_reason"): [seal],
        ("telemetry", "ota", "wifi_gate"): [gate],
        ("telemetry", "history", "prev_status"): [prev_status],
        ("telemetry", "history", "last_change"): [change_kinds],
    }
    return reg


def contract_values(contract, kind, name, key):
    section = contract["events"]["types"] if kind == "event" else contract["telemetry"]
    return section.get(name, {}).get("values", {}).get(key)


def diff_values(contract):
    """Every producer literal must be in the contract's list; every values entry must name a real key."""
    out = []
    for (kind, name, key), producers in sorted(producer_registry().items()):
        listed = contract_values(contract, kind, name, key)
        if listed is None:
            out.append(f"{kind} {name}.{key}: no values list in the contract")
            continue
        for producer in producers:
            found = producer()
            if not found:
                out.append(f"{kind} {name}.{key}: the firmware producer registry found no literals (stale registry entry?)")
            out += [f"{kind} {name}.{key}: firmware can produce '{v}' but the contract values list lacks it"
                    for v in sorted(found - set(listed))]
    return out


# Names whose literal assignments are scanned across ALL firmware sources (the registry-free net).
ENUM_FIELDS = ("reason", "kind", "stage", "seal_reason", "fail_reason", "flash_status", "bus_status", "power_status",
               "identity_status", "source")


def all_contract_values(contract, field):
    values = set()
    for t in contract["events"]["types"].values():
        values |= set(t.get("values", {}).get(field, []))
    for s in contract["telemetry"].values():
        values |= set(s.get("values", {}).get(field, []))
    return values


def scan_assigned_literals(sources):
    """{field: {literal: first file}} for `field = "lit"` / `field{"lit"}` / `field_ = "lit"` in the given C++ files."""
    pattern = re.compile(r"(?<![\w])(%s)_?\s*(?:=|\{)\s*%s" % ("|".join(ENUM_FIELDS), _LITERAL))
    found = {}
    for path in sources:
        for field, literal in pattern.findall(_read(path)):
            if not literal:
                continue  # "" means "not set yet" (empty values are omitted on the wire)
            found.setdefault(field, {}).setdefault(literal, Path(path).name)
    return found


def diff_assigned_literals(contract, sources):
    out = []
    for field, literals in sorted(scan_assigned_literals(sources).items()):
        listed = all_contract_values(contract, field)
        out += [f"{where}: literal '{lit}' is assigned to '{field}' but no contract values list for '{field}' has it"
                for lit, where in sorted(literals.items()) if lit not in listed]
    return out


def diff_values_structure(contract):
    out = []
    for kind, section in (("event", contract["events"]["types"]), ("telemetry", contract["telemetry"])):
        for name, entry in section.items():
            for key, listed in entry.get("values", {}).items():
                if key not in entry["keys"]:
                    out.append(f"{kind} {name}: values list for '{key}', which is not one of its keys")
                if not listed or len(set(listed)) != len(listed):
                    out.append(f"{kind} {name}.{key}: values list is empty or has duplicates")
    return out


def firmware_sources():
    return sorted(p for p in CORE.rglob("*") if p.suffix in (".h", ".cpp"))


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
        """mac + event + every documented key must fit the shared payload (put() drops overflow and flags it)."""
        capacity = int(re.search(r"using EventPayload = KvPayload<(\d+)>;", _read(KV_PAYLOAD_H)).group(1))
        for struct, (keys, _cond) in parse_event_payloads(_read(EVENTS_H)).items():
            self.assertLessEqual(2 + len(keys), capacity, f"{struct}: {2 + len(keys)} entries exceed payload capacity {capacity}")
        keys, _cond = parse_device_boot(_read(DEVICE_BOOT_H))
        self.assertLessEqual(2 + len(keys), capacity, f"device_boot: {2 + len(keys)} entries exceed payload capacity {capacity}")
        # the 8 identity keys of WP-ID-1c (board_name, board_rev, hw_sku_name, identity_status, identity_source_name,
        # id_source, key_id, id_block) are part of the count above: the full device_boot must fit
        for key in ("board_name", "board_rev", "hw_sku_name", "identity_status", "identity_source_name", "id_source", "key_id",
                    "id_block"):
            self.assertIn(key, keys)

    def test_device_boot_carries_the_change_and_the_build_sha(self):
        keys = self.contract["events"]["types"]["device_boot"]["keys"]
        for key in ("kind", "from_sha", "boot_id", "prev_sha"):
            self.assertIn(key, keys)
        for key in ("prev_sha", "changed_from_sha"):
            self.assertIn(key, self.contract["telemetry"]["history"]["keys"])
            self.assertIn(key, self.contract["telemetry"]["history"]["conditional"])

    def test_removed_events_are_gone_and_new_ones_are_listed(self):
        types = self.contract["events"]["types"]
        for gone in ("firmware_changed", "bus_connected", "bus_disconnected", "recipe_cleared"):
            self.assertNotIn(gone, types)
        for new in ("device_boot", "bus_status_changed", "recipe_changed", "verbose_debug_changed", "trial_extended",
                    "ota_failed", "setup_state_changed"):
            self.assertIn(new, types)
        self.assertEqual(types["profile_mismatch"]["keys"], ["newest_known", "detected"])
        self.assertIn("verbose_debug", self.contract["telemetry"]["system"]["keys"])

    def test_contract_version_matches_cpp_constant(self):
        self.assertEqual(self.contract["contract_version"], parse_contract_version(_read(CONFIG_H)))
        self.assertEqual(self.contract["contract_version"], 3)  # WP-SETUP-1: setup state, factory reset

    def test_identity_subpath_and_device_boot_carry_the_authenticity_stream(self):
        identity = self.contract["telemetry"]["identity"]
        for key in ("mac", "id_source", "key_id", "id_block", "hw_sku_name", "identity_source_name"):
            self.assertIn(key, identity["keys"])
        self.assertEqual(identity["conditional"], ["id_block"])
        boot = self.contract["events"]["types"]["device_boot"]
        for key in ("id_source", "key_id", "id_block", "hw_sku_name", "identity_source_name"):
            self.assertIn(key, boot["keys"])
        self.assertIn("id_block", boot["conditional"])
        self.assertEqual(identity["values"]["id_source"], [1, 2, 3])
        self.assertEqual(boot["values"]["id_source"], ["1", "2", "3"])
        self.assertEqual(identity["values"]["identity_source_name"], boot["values"]["identity_source_name"])

    def test_setup_state_surface_wp_setup1(self):
        """WP-SETUP-1: the advisory onboarding flag, its two services, its acknowledgement event and the NVS statistics."""
        c = self.contract
        self.assertEqual(c["services"]["complete_setup"], {"variables": {}})
        self.assertEqual(c["services"]["factory_reset"], {"variables": {"confirm": "string", "scope": "string"}})
        boot = c["events"]["types"]["device_boot"]
        self.assertIn("setup_state", boot["keys"])
        self.assertNotIn("setup_state", boot["conditional"])
        system = c["telemetry"]["system"]
        self.assertIn("setup_state", system["keys"])
        for key in ("nvs_used", "nvs_free", "nvs_total", "nvs_ns"):
            self.assertIn(key, system["keys"])
            self.assertIn(key, system["conditional"])  # omitted when nvs_get_stats fails: all four or none
        self.assertNotIn("setup_state", system["conditional"])
        # the NVS statistics belong to `system` only (device_boot and the other slices never pay for the read)
        for sub in ("static", "live", "identity"):
            self.assertFalse(any(k.startswith("nvs_") for k in c["telemetry"][sub]["keys"]))
        self.assertFalse(any(k.startswith("nvs_") for k in boot["keys"]))
        event = c["events"]["types"]["setup_state_changed"]
        self.assertEqual(event["keys"], ["state", "source", "changed", "persisted"])
        self.assertEqual(event["values"]["source"], ["complete", "reset_setup", "reset_full"])
        self.assertEqual(c["events"]["wire_types"]["setup_state_changed"], {"changed": "bool", "persisted": "bool"})

    def test_setup_state_never_shares_a_namespace_with_the_erased_ones(self):
        """The flag must survive reset_hvac_config and the brand-switch commit (both nvs_erase_all their namespace)."""
        setup_h = _read(SETUP_STATE_H)
        namespace = re.search(r'\*NAMESPACE = "(\w+)"', setup_h).group(1)
        self.assertEqual(namespace, "ohv_setup")
        for other in (_read(CORE / "modules" / "hvac" / "hvac_config.h"), _read(CORE / "modules" / "lifecycle" / "firmware_history.h")):
            self.assertNotIn(namespace, re.findall(r'NAMESPACE\s*=\s*"(\w+)"', other))
        self.assertEqual(re.search(r'ESPHOME_PREFS_NAMESPACE = "(\w+)"', setup_h).group(1), "esphome")

    def test_wire_types_name_real_keys_and_only_int_or_bool(self):
        """Event values travel as strings; wire_types says which keys are int / bool so HA coerces knowingly."""
        events = self.contract["events"]
        self.assertIn("STRING", events["wire_encoding"])
        for name, types in events["wire_types"].items():
            self.assertIn(name, events["types"], f"wire_types names unknown event {name}")
            for key, kind in types.items():
                self.assertIn(key, events["types"][name]["keys"], f"{name}.{key} is not a key of the event")
                self.assertIn(kind, ("int", "bool"), f"{name}.{key}: {kind}")
        # keys that are bool / int in firmware (spot checks of every family)
        boot = events["wire_types"]["device_boot"]
        for key in ("official_build", "verbose_debug", "hvac_online", "prev_official", "trial_active"):
            self.assertEqual(boot[key], "bool")
        for key in ("build_time", "id_source", "key_id", "baud", "boot_count", "prev_built", "contract_version"):
            self.assertEqual(boot[key], "int")
        self.assertNotIn("id_block", boot)
        self.assertNotIn("brand", boot)

    def test_recipe_changed_names_the_brand_and_device_boot_can_be_resent(self):
        self.assertIn("brand", self.contract["events"]["types"]["recipe_changed"]["keys"])
        self.assertNotIn("brand", self.contract["events"]["types"]["recipe_changed"]["conditional"])
        self.assertEqual(self.contract["services"]["resend_device_boot"], {"variables": {}})

    def test_static_slice_reports_contract_version(self):
        self.assertIn("contract_version", self.contract["telemetry"]["static"]["keys"])
        self.assertIn("HA_CONTRACT_VERSION", _read(TELEMETRY_CPP))

    def test_values_lists_cover_every_firmware_producer(self):
        self.assertEqual(diff_values(self.contract), [])

    def test_no_firmware_literal_for_an_enumerated_key_is_missing_anywhere(self):
        self.assertEqual(diff_assigned_literals(self.contract, firmware_sources()), [])

    def test_values_lists_are_well_formed(self):
        self.assertEqual(diff_values_structure(self.contract), [])

    def test_contract_values_the_handoffs_rely_on(self):
        """Values HA acts on by name; each was once missing or added late (image_verify_failed slipped through)."""
        refused = contract_values(self.contract, "event", "slot_swap_refused", "reason")
        self.assertEqual(sorted(refused), ["image_verify_failed", "inactive_slot_invalid", "trial_active"])
        self.assertIn("ota_failed", self.contract["events"]["types"])
        self.assertEqual(contract_values(self.contract, "event", "ota_failed", "stage"),
                         ["auth", "prepare", "write", "verify", "finish", "unknown"])
        # prev_status is never `pending` on the wire after setup() (the other slot is inspected before the banner)
        self.assertNotIn("pending", contract_values(self.contract, "telemetry", "history", "prev_status"))
        self.assertNotIn("hvac_online", contract_values(self.contract, "event", "bus_status_changed", "reason"))
        self.assertNotIn("timeout", contract_values(self.contract, "event", "bus_status_changed", "status"))  # reason only
        self.assertIn("timeout", contract_values(self.contract, "event", "bus_status_changed", "reason"))
        self.assertEqual(contract_values(self.contract, "event", "recipe_changed", "source"),
                         ["service", "reset", "brand_switch"])
        self.assertEqual(contract_values(self.contract, "event", "trial_extended", "reason"), ["wifi_waiting"])
        self.assertNotIn("pending", contract_values(self.contract, "event", "device_boot", "prev_status"))
        self.assertEqual(contract_values(self.contract, "event", "device_boot", "kind"),
                         contract_values(self.contract, "telemetry", "history", "last_change"))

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

    def test_detects_a_new_device_boot_key(self):
        drifted = _read(DEVICE_BOOT_H).replace('w.put("boot_id", boot_id);', 'w.put("boot_id", boot_id);\n  w.put("zzz_new", 1);')
        self.assertTrue(any("zzz_new" in d for d in diff_events(self.contract, _read(EVENTS_H), _read(EVENTS_CPP), drifted)))

    def test_detects_a_new_key_inside_a_shared_field_group(self):
        drifted = _read(FIELD_GROUPS_H).replace('w.put("baud", v.baud);', 'w.put("baud", v.baud);\n  w.put("zzz_group", 1);')
        telemetry = parse_telemetry(_read(TELEMETRY_H), drifted)
        self.assertIn("zzz_group", telemetry["live"][0])
        self.assertIn("zzz_group", telemetry["bus"][0])

    def test_field_groups_expand_into_telemetry_and_events(self):
        telemetry = parse_telemetry(_read(TELEMETRY_H))
        for key in ("recipe", "recipe_src", "recipe_ovr", "uart_cfg", "baud", "bus_status", "hvac_online"):
            self.assertIn(key, telemetry["live"][0])
            self.assertIn(key, telemetry["bus"][0])
        for key in ("recipe_caps", "contract_version", "reset_reason", "boot_count"):
            self.assertIn(key, telemetry["static"][0])
        self.assertIn("wifi_gate", telemetry["ota"][1])  # conditional inside write_ota_state
        self.assertIn("trial_active", telemetry["ota"][0])
        recipe_changed = parse_event_payloads(_read(EVENTS_H))["RecipeChangedEvent"]
        self.assertEqual(sorted(recipe_changed[0]),
                         sorted(["source", "brand", "recipe", "recipe_src", "recipe_ovr", "uart_cfg", "baud", "persisted"]))

    def test_detects_a_missing_value_in_a_list(self):
        drifted = json.loads(json.dumps(self.contract))
        drifted["events"]["types"]["slot_swap_refused"]["values"]["reason"].remove("image_verify_failed")
        self.assertTrue(any("image_verify_failed" in d for d in diff_values(drifted)))

    def test_detects_a_missing_values_list(self):
        drifted = json.loads(json.dumps(self.contract))
        del drifted["telemetry"]["ota"]["values"]["flash_status"]
        self.assertTrue(any("ota.flash_status" in d and "no values list" in d for d in diff_values(drifted)))

    def test_detects_a_new_literal_in_a_registered_producer(self):
        text = _read(OTA_SLOT_MANAGER_CPP).replace('return "stack_headroom_low";', 'return "zzz_new_cause";', 1)
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / "ota_slot_manager.cpp"
            fake.write_text(text, encoding="utf-8")
            produced = fn_literals(fake, "qualification_failure_to_rollback_cause")
            self.assertIn("zzz_new_cause", produced)
            listed = set(contract_values(self.contract, "event", "ota_rollback", "reason"))
            self.assertEqual(produced - listed, {"zzz_new_cause"})

    def test_detects_a_new_assigned_literal_anywhere(self):
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / "some_new_module.cpp"
            fake.write_text('void f(Evt &evt) {\n  evt.reason = "zzz_unlisted";\n  evt.kind = "update";\n}\n', encoding="utf-8")
            diff = diff_assigned_literals(self.contract, [fake])
            self.assertEqual(len(diff), 1)
            self.assertIn("zzz_unlisted", diff[0])

    def test_function_body_extraction_finds_the_producers(self):
        self.assertIn("reset_during_trial", _read(OTA_SLOT_MANAGER_CPP))
        self.assertEqual(fn_literals(OTA_FAILURE_H, "classify_ota_error", 0),
                         {"auth", "prepare", "write", "verify", "finish", "unknown"})
        self.assertEqual(fn_literals(WIFI_GATE_CPP, "no_such_function"), set())


class TestHaIntegration(unittest.TestCase):
    """Cross-check against the sibling Home Assistant repo (skipped when it is not checked out)."""

    @classmethod
    def setUpClass(cls):
        env = os.environ.get("OPENHVAC_HA_REPO")
        root = Path(env) if env else REPO_ROOT.parent / "ha-linkerlabs"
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
