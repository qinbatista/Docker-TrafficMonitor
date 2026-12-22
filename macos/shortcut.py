"""Generate a signed, credential-free Apple Shortcut for a private HTTPS origin."""
import argparse
import os
import plistlib
import subprocess
import uuid
from pathlib import Path
from urllib.parse import urlsplit

TITLE = "本月流量"
KEY_PATH = "TrafficMonitor/api-key.txt"


def text(prefix, ref=None):
    data = {"string": prefix}
    if ref:
        marker = len(prefix.encode("utf-16-le")) // 2
        data["attachmentsByRange"] = {"{%d, 1}" % marker: ref["Value"]}
        data["string"] += "\ufffc"
    return {"Value": data, "WFSerializationType": "WFTextTokenString"}


def workflow(origin, limit, *, as_text=False):
    maximum = 100 if as_text else 32
    address = urlsplit(origin)
    if (address.scheme != "https" or not address.hostname or address.username is not None or
            address.path not in ("", "/") or address.query or address.fragment or not 1 <= limit <= maximum):
        raise ValueError(f"Expected an HTTPS origin and a limit between 1 and {maximum}")
    actions = []

    def action(identifier, name, **fields):
        uid = str(uuid.uuid4()).upper()
        fields.update({"UUID": uid, "CustomOutputName": name})
        actions.append({"WFWorkflowActionIdentifier": "is.workflow.actions." + identifier, "WFWorkflowActionParameters": fields})
        return {"WFSerializationType": "WFTextTokenAttachment",
                "Value": {"Type": "ActionOutput", "OutputUUID": uid, "OutputName": name}}

    def require_value(value, error):
        group = str(uuid.uuid4()).upper()
        condition = {"Type": "Variable", "Variable": value}
        action("conditional", "检查内容", GroupingIdentifier=group, WFControlFlowMode=0, WFCondition=101, WFInput=condition)
        action("showresult", "提示", Text=text(error))
        action("exit", "停止运行")
        action("conditional", "结束检查", GroupingIdentifier=group, WFControlFlowMode=2)

    key_file = action("documentpicker.open", "流量查询密钥", WFGetFilePath=KEY_PATH, WFShowFilePicker=False, WFFileErrorIfNotFound=False)
    key = action("detect.text", "只读密钥", WFInput=key_file)
    require_value(key, "未读取到月报密钥。请在「文件」中检查 iCloud 云盘 → 快捷指令 → TrafficMonitor → api-key.txt。")
    header = {"WFItemType": 0, "WFKey": text("Authorization"), "WFValue": text("Bearer ", key)}
    headers = {"WFSerializationType": "WFDictionaryFieldValue", "Value": {"WFDictionaryFieldValueItems": [header]}}
    kind = "text" if as_text else "png"
    endpoint = origin.rstrip("/") + f"/v1/month?format={kind}&limit={limit}"
    reply = action("downloadurl", "实时月报", WFURL=text(endpoint), WFHTTPMethod="GET", WFHTTPHeaders=headers, ShowHeaders=True)
    summary = action("detect.text", "月报正文", WFInput=reply) if as_text else reply
    require_value(summary, "没有收到月报。请检查网络和快捷指令的联网权限，再试一次。")
    if as_text:
        action("showresult", TITLE, Text=text("", summary))
    else:
        action("previewdocument", TITLE, WFInput=summary)
    return {"WFWorkflowName": TITLE, "WFWorkflowActions": actions,
            "WFWorkflowIcon": {"WFWorkflowIconGlyphNumber": 59662, "WFWorkflowIconStartColor": 946986751},
            "WFWorkflowMinimumClientVersion": 900, "WFWorkflowMinimumClientVersionString": "900",
            "WFWorkflowClientVersion": "9999", "WFWorkflowTypes": [], "WFWorkflowImportQuestions": [],
            "WFWorkflowInputContentItemClasses": [], "WFWorkflowOutputContentItemClasses": [],
            "WFQuickActionSurfaces": [], "WFWorkflowHasShortcutInputVariables": False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("origin")
    parser.add_argument("--text", action="store_true", help="Show a text dialog instead of a PNG")
    parser.add_argument("--limit", type=int, default=10)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    build = options.work.resolve(strict=True)
    unsigned = build / "unsigned.shortcut"
    signed = build / (TITLE + ".shortcut")
    report = workflow(options.origin, options.limit, as_text=options.text)
    unsigned.write_bytes(plistlib.dumps(report, fmt=plistlib.FMT_BINARY))
    subprocess.run(["shortcuts", "sign", "--mode", "anyone", "--input", unsigned, "--output", signed], check=True, timeout=90)
    payload = signed.read_bytes()
    if not payload.startswith(b"AEA1"):
        raise RuntimeError("Signing did not produce a shortcut archive")
    with (options.output.resolve(strict=True) / signed.name).open("xb") as target:
        target.write(payload)


if __name__ == "__main__":
    os.umask(0o077)
    main()
