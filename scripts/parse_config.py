"""Parse a 1C metadata source tree (1C:EDT .mdo project or Designer XML dump)
and emit normalized metadata names ready for dictionary/corpus building.

Supported sources (auto-detected):
  * 1C:EDT project: <root>/Configuration/Configuration.mdo (root = src dir)
  * Designer dump:  <root>/Configuration.xml

Output directory (--out):
  meta.json      format, source, object/member counts
  names.jsonl    one identifier per line with owner/kind/synonym/frequency
  owners.json    owner -> members (attributes, tabular sections, forms, commands...)
  synonyms.jsonl non-identifier presentation strings (never used for completion)
  corpus.txt     synthetic identifier lines for model training
  stats.json     kind counts and rejects

Module texts are not exported; for common modules only exported procedure/function
names are collected (kind "exportMethod").
"""
from __future__ import annotations

import argparse
import collections
import json
import re
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

IDENT_RE = re.compile(r"[A-Za-zА-Яа-яЁё_][A-Za-zА-Яа-яЁё0-9_]*\Z")
TOKEN_RE = re.compile(r"[A-Za-zА-Яа-яЁё_][A-Za-zА-Яа-яЁё0-9_]*")
EXPORT_HEAD_RE = re.compile(
    r"^[ \t]*(?:Асинх[ \t]+)?(?:Процедура|Функция)[ \t]+"
    r"([A-Za-zА-Яа-яЁё_][A-Za-zА-Яа-яЁё0-9_]*)[ \t]*\(",
    re.MULTILINE,
)
REGION_EVENT_RE = re.compile(
    r"^[ \t]*#(?:Область[ \t]+([^\r\n/]+)|КонецОбласти)\b",
    re.MULTILINE,
)
API_REGIONS_ORDER = ("ПрограммныйИнтерфейс", "СлужебныйПрограммныйИнтерфейс")
API_REGIONS = frozenset(r.casefold() for r in API_REGIONS_ORDER)


def extract_export_methods(text: str, regions: frozenset[str] = API_REGIONS) -> list[str]:
    """Exported procedures/functions declared inside the public API regions
    (#Область ПрограммныйИнтерфейс / СлужебныйПрограммныйИнтерфейс)."""
    events: list[tuple[int, int, str]] = []
    for m in REGION_EVENT_RE.finditer(text):
        name = (m.group(1) or "").strip().casefold()
        events.append((m.start(), 0 if m.group(1) is not None else 1, name))

    out: list[str] = []
    stack: list[str] = []
    ei = 0
    for m in EXPORT_HEAD_RE.finditer(text):
        while ei < len(events) and events[ei][0] < m.start():
            _, kind, name = events[ei]
            if kind == 0:
                stack.append(name)
            elif stack:
                stack.pop()
            ei += 1
        if not any(seg in regions for seg in stack):
            continue
        name = m.group(1)
        i = m.end()  # just after '('
        depth = 1
        while i < len(text) and depth:
            ch = text[i]
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            i += 1
        if depth:
            continue
        tail = text[i:i + 80]
        tm = re.match(r"\s*Экспорт\b", tail)
        if tm:
            out.append(name)
    return out


def module_bsl_paths(root: Path, module_name: str) -> list[Path]:
    """Find Module.bsl files of a common module in EDT or Designer layout."""
    base = root / "CommonModules" / module_name
    if not base.is_dir():
        return []
    prefer = [p for p in base.rglob("Module.bsl") if p.is_file()]
    # EDT: CommonModules/<name>/Module.bsl; Designer: CommonModules/<name>/Ext/Module.bsl
    prefer.sort(key=lambda p: (len(p.relative_to(base).parts), str(p)))
    return prefer

# folder name -> (kind, russian kind, is_object)
FOLDER_KIND = {
    "Catalogs": ("catalog", "Справочник"),
    "Documents": ("document", "Документ"),
    "Enums": ("enum", "Перечисление"),
    "InformationRegisters": ("informationRegister", "РегистрСведений"),
    "AccumulationRegisters": ("accumulationRegister", "РегистрНакопления"),
    "AccountingRegisters": ("accountingRegister", "РегистрБухгалтерии"),
    "CalculationRegisters": ("calculationRegister", "РегистрРасчета"),
    "ChartOfAccounts": ("chartOfAccounts", "ПланСчетов"),
    "ChartsOfAccounts": ("chartOfAccounts", "ПланСчетов"),
    "ChartsOfCharacteristicTypes": ("chartOfCharacteristicTypes", "ПланВидовХарактеристик"),
    "ChartsOfCalculationTypes": ("chartOfCalculationTypes", "ПланВидовРасчета"),
    "BusinessProcesses": ("businessProcess", "БизнесПроцесс"),
    "Tasks": ("task", "Задача"),
    "Reports": ("report", "Отчет"),
    "DataProcessors": ("dataProcessor", "Обработка"),
    "CommonModules": ("commonModule", "ОбщийМодуль"),
    "CommonForms": ("commonForm", "ОбщаяФорма"),
    "CommonCommands": ("commonCommand", "ОбщаяКоманда"),
    "CommonAttributes": ("commonAttribute", "ОбщийРеквизит"),
    "CommonTemplates": ("commonTemplate", "ОбщийМакет"),
    "CommonPictures": ("commonPicture", "ОбщаяКартинка"),
    "Constants": ("constant", "Константа"),
    "Subsystems": ("subsystem", "Подсистема"),
    "Roles": ("role", "Роль"),
    "ExchangePlans": ("exchangePlan", "ПланОбмена"),
    "DocumentJournals": ("documentJournal", "ЖурналДокументов"),
    "FilterCriteria": ("filterCriterion", "КритерийОтбора"),
    "FunctionalOptions": ("functionalOption", "ФункциональнаяОпция"),
    "FunctionalOptionsParameters": ("functionalOptionsParameter", "ПараметрФункциональнойОпции"),
    "DefinedTypes": ("definedType", "ОпределяемыйТип"),
    "EventSubscriptions": ("eventSubscription", "ПодпискаНаСобытие"),
    "ScheduledJobs": ("scheduledJob", "РегламентноеЗадание"),
    "SessionParameters": ("sessionParameter", "ПараметрСеанса"),
    "SettingsStorages": ("settingsStorage", "ХранилищеНастроек"),
    "StyleItems": ("styleItem", "ЭлементСтиля"),
    "WebServices": ("webService", "WebСервис"),
    "HTTPServices": ("httpService", "HTTPСервис"),
    "XDTOPackages": ("xdtoPackage", "XDTOПакет"),
    "CommandGroups": ("commandGroup", "ГруппаКоманд"),
}

# member container tag -> (kind, russian label)
MEMBER_TAGS = {
    "attributes": ("attribute", "Реквизит"),
    "tabularSections": ("tabularSection", "ТабличнаяЧасть"),
    "dimensions": ("dimension", "Измерение"),
    "resources": ("resource", "Ресурс"),
    "enumValues": ("enumValue", "ЗначениеПеречисления"),
    "forms": ("form", "Форма"),
    "commands": ("command", "Команда"),
    "templates": ("template", "Макет"),
    "items": ("predefined", "Предопределенное"),
}

# used to build corpus lines like "Справочники.Номенклатура"
PLURAL = {
    "catalog": "Справочники",
    "document": "Документы",
    "enum": "Перечисления",
    "informationRegister": "РегистрыСведений",
    "accumulationRegister": "РегистрыНакопления",
    "accountingRegister": "РегистрыБухгалтерии",
    "calculationRegister": "РегистрыРасчета",
    "chartOfAccounts": "ПланыСчетов",
    "chartOfCharacteristicTypes": "ПланыВидовХарактеристик",
    "chartOfCalculationTypes": "ПланыВидовРасчета",
    "businessProcess": "БизнесПроцессы",
    "task": "Задачи",
    "report": "Отчеты",
    "dataProcessor": "Обработки",
    "constant": "Константы",
    "commonModule": "ОбщиеМодули",
    "exchangePlan": "ПланыОбмена",
}


def local(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def child_text(elem: ET.Element, name: str) -> str | None:
    for ch in elem:
        if local(ch.tag) == name:
            return (ch.text or "").strip()
    return None


def synonym_of(elem: ET.Element) -> str:
    for ch in elem:
        if local(ch.tag) == "synonym":
            key = None
            value = None
            for p in ch:
                if local(p.tag) == "key":
                    key = (p.text or "").strip()
                elif local(p.tag) == "value":
                    value = (p.text or "").strip()
            if key in (None, "ru") and value:
                return value
    return ""


@dataclass
class Rec:
    name: str
    low: str
    kind: str
    owner: str = ""
    owner_kind: str = ""
    container: str = ""
    synonym: str = ""
    source: str = ""
    freq: int = 0


@dataclass
class Owner:
    kind: str
    ru_kind: str
    folders: dict[str, list[str]] = field(default_factory=lambda: collections.defaultdict(list))


class ParseError(RuntimeError):
    pass


def detect_format(src: Path) -> tuple[str, Path]:
    src = src.resolve()
    candidates = [src, *sorted(p for p in src.iterdir() if p.is_dir())] if src.is_dir() else []
    for base in candidates:
        if (base / "Configuration" / "Configuration.mdo").is_file():
            return "edt", base
        if (base / "Configuration.xml").is_file():
            return "designer", base
    # deeper search (project folder may contain src/)
    for base in candidates:
        for p in base.glob("*/Configuration/Configuration.mdo"):
            return "edt", p.parent.parent
        for p in base.glob("*/Configuration.xml"):
            return "designer", p.parent
    raise ParseError(f"no EDT (Configuration/Configuration.mdo) or Designer (Configuration.xml) under {src}")


def parse_edt(src: Path, root: Path, rejects: collections.Counter,
              regions: frozenset[str] = API_REGIONS) -> list[Rec]:
    recs: list[Rec] = []
    for p in sorted(root.rglob("*.mdo")):
        rel = p.relative_to(root)
        parts = rel.parts
        if len(parts) < 2:
            continue
        folder = parts[0]
        if folder == "Configuration":
            continue
        kind, ru_kind = FOLDER_KIND.get(folder, ("", ""))
        try:
            tree = ET.parse(p)
        except ET.ParseError as exc:
            rejects["xml-error"] += 1
            print(f"warn: {rel}: {exc}", file=sys.stderr)
            continue
        root_el = tree.getroot()
        tag = local(root_el.tag)
        if not kind:
            kind = re.sub(r"(?<!^)(?=[A-Z])", "", tag).lower() or tag.lower()
            ru_kind = tag
        obj_name = child_text(root_el, "name") or ""
        if not obj_name:
            rejects["no-object-name"] += 1
            continue
        if not IDENT_RE.match(obj_name):
            rejects["invalid-object-name"] += 1
            continue
        owner = f"{ru_kind}.{obj_name}"
        recs.append(Rec(obj_name, obj_name.lower(), kind, owner_kind=kind,
                        synonym=synonym_of(root_el), source=str(rel)))
        if kind == "commonModule":
            for mp in module_bsl_paths(root, p.parent.name)[:1]:
                try:
                    mtext = mp.read_text("utf8", "replace")
                except OSError:
                    continue
                for meth in extract_export_methods(mtext, regions):
                    if not IDENT_RE.match(meth):
                        continue
                    recs.append(Rec(meth, meth.lower(), "exportMethod", owner=owner,
                                    owner_kind=kind, source=str(mp.relative_to(root))))
        for ch in root_el:
            mtag = local(ch.tag)
            if mtag == "predefined":
                for it in ch:
                    if local(it.tag) != "items":
                        continue
                    mname = child_text(it, "name") or ""
                    if not mname or not IDENT_RE.match(mname):
                        continue
                    recs.append(Rec(mname, mname.lower(), "predefined", owner=owner,
                                    owner_kind=kind, synonym="", source=str(rel)))
                continue
            if mtag not in MEMBER_TAGS:
                continue
            mkind, _label = MEMBER_TAGS[mtag]
            mname = child_text(ch, "name") or ""
            if not mname:
                continue
            if not IDENT_RE.match(mname):
                rejects[f"invalid-{mkind}-name"] += 1
                continue
            recs.append(Rec(mname, mname.lower(), mkind, owner=owner, owner_kind=kind,
                            synonym=synonym_of(ch), source=str(rel)))
            if mkind == "tabularSection":
                for sub in ch:
                    if local(sub.tag) != "attributes":
                        continue
                    sname = child_text(sub, "name") or ""
                    if not sname:
                        continue
                    if not IDENT_RE.match(sname):
                        rejects["invalid-tabular-attribute-name"] += 1
                        continue
                    recs.append(Rec(sname, sname.lower(), "tabularSectionAttribute", owner=owner,
                                    owner_kind=kind, container=mname, synonym=synonym_of(sub),
                                    source=str(rel)))
    return recs


def _designer_object(root_el: ET.Element):
    """Return (object element, properties element) for a Designer metadata card."""
    for ch in root_el:
        if local(ch.tag) == "Properties":
            return root_el, ch
    return None, None


def parse_designer(src: Path, root: Path, rejects: collections.Counter,
                   regions: frozenset[str] = API_REGIONS) -> list[Rec]:
    recs: list[Rec] = []
    for folder, (kind, ru_kind) in FOLDER_KIND.items():
        d = root / folder
        if not d.is_dir():
            continue
        for p in sorted(d.glob("*.xml")):
            rel = p.relative_to(root)
            try:
                tree = ET.parse(p)
            except ET.ParseError:
                rejects["xml-error"] += 1
                continue
            meta = tree.getroot()
            if local(meta.tag) != "MetaDataObject":
                continue
            obj_el = None
            for ch in meta:
                obj_el = ch
                break
            if obj_el is None:
                continue
            props = None
            for ch in obj_el:
                if local(ch.tag) == "Properties":
                    props = ch
                    break
            if props is None:
                continue
            obj_name = child_text(props, "Name") or ""
            if not obj_name or not IDENT_RE.match(obj_name):
                rejects["invalid-object-name"] += 1
                continue
            owner = f"{ru_kind}.{obj_name}"
            recs.append(Rec(obj_name, obj_name.lower(), kind, owner_kind=kind, source=str(rel)))
            if kind == "commonModule":
                for mp in module_bsl_paths(root, p.stem)[:1]:
                    try:
                        mtext = mp.read_text("utf8", "replace")
                    except OSError:
                        continue
                    for meth in extract_export_methods(mtext, regions):
                        if not IDENT_RE.match(meth):
                            continue
                        recs.append(Rec(meth, meth.lower(), "exportMethod", owner=owner,
                                        owner_kind=kind, source=str(mp.relative_to(root))))
            # child objects live in ChildObjects / nested containers
            for ch in obj_el.iter():
                tag = local(ch.tag)
                if tag == "Properties":
                    continue
                if tag not in ("Attribute", "TabularSection", "EnumValue", "Dimension",
                               "Resource", "Form", "Command", "Template"):
                    continue
                # only direct-ish metadata declarations: must have Properties/Name
                props2 = None
                for sub in ch:
                    if local(sub.tag) == "Properties":
                        props2 = sub
                        break
                if props2 is None:
                    continue
                mname = child_text(props2, "Name") or ""
                if not mname or not IDENT_RE.match(mname):
                    continue
                map_kind = {
                    "Attribute": "attribute", "TabularSection": "tabularSection",
                    "EnumValue": "enumValue", "Dimension": "dimension",
                    "Resource": "resource", "Form": "form", "Command": "command",
                    "Template": "template",
                }[tag]
                container = ""
                if tag == "Attribute":
                    # if it is inside a TabularSection, record its container
                    parent_ts = None
                    for ts in obj_el.iter():
                        if local(ts.tag) != "TabularSection":
                            continue
                        for sub in ts.iter():
                            if sub is ch:
                                parent_ts = child_text(
                                    next((x for x in ts if local(x.tag) == "Properties"), ts), "Name")
                    if parent_ts:
                        container = parent_ts or ""
                        map_kind = "tabularSectionAttribute"
                recs.append(Rec(mname, mname.lower(), map_kind, owner=owner, owner_kind=kind,
                                container=container, source=str(rel)))
    # de-dup designer nested walks (same attribute may be visited twice via parent loops)
    seen = set()
    out = []
    for r in recs:
        key = (r.low, r.kind, r.owner, r.container)
        if key in seen:
            continue
        seen.add(key)
        out.append(r)
    return out


def count_tokens(paths: list[Path]) -> collections.Counter:
    c: collections.Counter = collections.Counter()
    for p in paths:
        try:
            text = p.read_text("utf8", "replace")
        except OSError:
            continue
        c.update(TOKEN_RE.findall(text))
    return c


def build(src: Path, out: Path, regions: frozenset[str] = API_REGIONS) -> dict:
    fmt, root = detect_format(src)
    rejects: collections.Counter = collections.Counter()
    if fmt == "edt":
        recs = parse_edt(src, root, rejects, regions)
    else:
        recs = parse_designer(src, root, rejects, regions)

    mdo_files = list(root.rglob("*.mdo")) if fmt == "edt" else list(root.rglob("*.xml"))
    bsl_files = list(root.rglob("*.bsl"))
    token_freq = count_tokens(mdo_files)
    mod_freq = count_tokens(bsl_files) if bsl_files else collections.Counter()

    # dedupe: one record per (low, kind, owner, container), summing freq later
    grouped: dict[tuple, Rec] = {}
    for r in recs:
        key = (r.low, r.kind, r.owner, r.container)
        if key not in grouped:
            grouped[key] = r
        else:
            if not grouped[key].synonym and r.synonym:
                grouped[key].synonym = r.synonym
    out_recs = list(grouped.values())

    owners: dict[str, Owner] = {}
    for r in out_recs:
        if not r.owner:
            continue
        o = owners.get(r.owner)
        if o is None:
            o = Owner(kind=r.owner_kind, ru_kind=r.owner.split(".", 1)[0])
            owners[r.owner] = o
        if r.kind in ("attribute", "tabularSectionAttribute", "dimension", "resource"):
            folder = "tabularSections" if r.container else "attributes"
            if r.container:
                key = r.container
                o.folders.setdefault("tabularSections", [])
                if key not in o.folders["tabularSections"]:
                    o.folders["tabularSections"].append(key)
                o.folders.setdefault("tabularSectionAttributes", [])
                if f"{r.container}.{r.name}" not in o.folders["tabularSectionAttributes"]:
                    o.folders["tabularSectionAttributes"].append(f"{r.container}.{r.name}")
            else:
                folder = "dimensions" if r.kind == "dimension" else ("resources" if r.kind == "resource" else "attributes")
                o.folders.setdefault(folder, [])
                if r.name not in o.folders[folder]:
                    o.folders[folder].append(r.name)
        elif r.kind == "exportMethod":
            o.folders.setdefault("methods", [])
            if r.name not in o.folders["methods"]:
                o.folders["methods"].append(r.name)
        else:
            o.folders.setdefault(f"{r.kind}s", [])
            if r.name not in o.folders[f"{r.kind}s"]:
                o.folders[f"{r.kind}s"].append(r.name)

    out.mkdir(parents=True, exist_ok=True)
    kind_counts = collections.Counter()
    synonyms = []
    lines = []
    for r in sorted(out_recs, key=lambda x: (x.low, x.kind, x.owner, x.container)):
        f = token_freq.get(r.name, 0) + mod_freq.get(r.name, 0)
        r.freq = f
        kind_counts[r.kind] += 1
        rec = {
            "name": r.name, "low": r.low, "kind": r.kind, "owner": r.owner,
            "owner_kind": r.owner_kind, "container": r.container,
            "synonym": r.synonym, "freq": f, "source": r.source,
        }
        lines.append(json.dumps(rec, ensure_ascii=False))
        if r.synonym:
            synonyms.append(json.dumps({"low": r.low, "synonym": r.synonym}, ensure_ascii=False))
    (out / "names.jsonl").write_text("\n".join(lines) + ("\n" if lines else ""))
    (out / "synonyms.jsonl").write_text("\n".join(synonyms) + ("\n" if synonyms else ""))
    owners_json = {
        k: {"kind": o.kind, "ru_kind": o.ru_kind, **{f: v for f, v in o.folders.items()}}
        for k, o in sorted(owners.items())
    }
    (out / "owners.json").write_text(json.dumps(owners_json, ensure_ascii=False, indent=1) + "\n")

    # corpus lines: qualified metadata paths and dot-access patterns
    corpus: list[str] = []
    for k, o in owners_json.items():
        ru, name = k.split(".", 1)
        kind = owners[k].kind
        corpus.append(k)
        if kind in PLURAL:
            corpus.append(f"{PLURAL[kind]}.{name}")
        for attr in o.get("attributes", []):
            corpus.append(f"{k}.{attr}")
            corpus.append(f"{name}.{attr}")
        for ts in o.get("tabularSections", []):
            corpus.append(f"{k}.{ts}")
            corpus.append(f"{name}.{ts}")
        for tsa in o.get("tabularSectionAttributes", []):
            corpus.append(f"{name}.{tsa}")
        for enum_value in o.get("enumValues", []):
            corpus.append(f"{k}.{enum_value}")
        for form in o.get("forms", []):
            corpus.append(f"{k}.{form}")
        for cmd in o.get("commands", []):
            corpus.append(f"{k}.{cmd}")
        for meth in o.get("methods", []):
            corpus.append(f"{name}.{meth}")
            corpus.append(f"{k}.{meth}")
    # objects without owners? (common modules etc have owners; safe)
    (out / "corpus.txt").write_text("\n".join(dict.fromkeys(corpus)) + ("\n" if corpus else ""))

    meta = {
        "format": fmt,
        "src": str(root),
        "objects": sum(1 for r in out_recs if not r.owner),
        "records": len(out_recs),
        "owners": len(owners),
        "bsl_files": len(bsl_files),
        "kinds": dict(sorted(kind_counts.items())),
        "rejects": dict(rejects),
    }
    (out / "meta.json").write_text(json.dumps(meta, ensure_ascii=False, indent=1) + "\n")
    (out / "stats.json").write_text(json.dumps({"meta": meta, "kinds": dict(kind_counts),
                                                 "rejects": dict(rejects)}, ensure_ascii=False,
                                                indent=1) + "\n")
    return meta


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src", type=Path, required=True, help="EDT project (src) or Designer dump dir")
    ap.add_argument("--out", type=Path, required=True, help="output directory")
    ap.add_argument("--regions", default=",".join(API_REGIONS_ORDER),
                    help="comma-separated #Область names whose exported methods to collect")
    args = ap.parse_args()
    regions = frozenset(r.strip().casefold() for r in args.regions.split(",") if r.strip())
    meta = build(args.src, args.out, regions)
    print(json.dumps(meta, ensure_ascii=False, indent=1))


if __name__ == "__main__":
    main()
