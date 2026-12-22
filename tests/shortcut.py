"""Check the mobile workflow wiring using a synthetic origin and no user data."""
import plistlib
import runpy
from pathlib import Path

workflow = runpy.run_path(str(Path(__file__).resolve().parents[1] / "macos/shortcut.py"))["workflow"]


def check_output(token, source, prefix):
    value = token["Value"]
    assert value["string"] == prefix + "\ufffc"
    position = len(prefix.encode("utf-16-le")) // 2
    attachment = value["attachmentsByRange"]["{%d, 1}" % position]
    assert attachment["OutputUUID"] == source["UUID"] and attachment["Type"] == "ActionOutput"


def check_empty_branch(actions, index, source):
    begin, notice, stop, end = actions[index:index + 4]
    check = begin["WFWorkflowActionParameters"]
    close = end["WFWorkflowActionParameters"]
    assert begin["WFWorkflowActionIdentifier"] == end["WFWorkflowActionIdentifier"] == "is.workflow.actions.conditional"
    assert check["WFControlFlowMode"] == 0 and close["WFControlFlowMode"] == 2
    assert check["GroupingIdentifier"] == close["GroupingIdentifier"]
    assert check["WFCondition"] == 101 and check["WFInput"]["Variable"]["Value"]["OutputUUID"] == source["UUID"]
    assert notice["WFWorkflowActionIdentifier"] == "is.workflow.actions.showresult"
    assert notice["WFWorkflowActionParameters"]["Text"]["Value"]["string"].strip()
    assert stop["WFWorkflowActionIdentifier"] == "is.workflow.actions.exit"


def check_workflow(as_text=False):
    origin = "https://example.com:8443"
    report = workflow(origin, 9, as_text=True) if as_text else workflow(origin, 9)
    data = plistlib.dumps(report, fmt=plistlib.FMT_BINARY)
    actions = plistlib.loads(data)["WFWorkflowActions"]
    fields = [action["WFWorkflowActionParameters"] for action in actions]
    identifiers = [action["WFWorkflowActionIdentifier"] for action in actions]
    assert len(set(f["UUID"] for f in fields)) == len(fields) == (13 if as_text else 12)
    assert fields[0]["WFGetFilePath"] == "TrafficMonitor/api-key.txt"
    assert fields[0]["WFShowFilePicker"] is False and fields[0]["WFFileErrorIfNotFound"] is False
    for i in ((1, 7) if as_text else (1,)):
        assert identifiers[i] == "is.workflow.actions.detect.text"
        assert fields[i]["WFInput"]["Value"]["OutputUUID"] == fields[i - 1]["UUID"]
        check_empty_branch(actions, i + 1, fields[i])
    request = fields[6]
    assert identifiers[6] == "is.workflow.actions.downloadurl" and request["WFHTTPMethod"] == "GET"
    kind = "text" if as_text else "png"
    assert request["WFURL"]["Value"]["string"] == origin + f"/v1/month?format={kind}&limit=9"
    header, = request["WFHTTPHeaders"]["Value"]["WFDictionaryFieldValueItems"]
    assert header["WFKey"]["Value"]["string"] == "Authorization"
    check_output(header["WFValue"], fields[1], "Bearer ")
    if not as_text:
        check_empty_branch(actions, 7, request)
        assert identifiers[-1] == "is.workflow.actions.previewdocument"
        assert fields[-1]["WFInput"]["Value"]["OutputUUID"] == request["UUID"]
        assert identifiers.count("is.workflow.actions.detect.text") == 1
        assert identifiers.count("is.workflow.actions.previewdocument") == 1
        return
    assert "is.workflow.actions.previewdocument" not in identifiers
    assert identifiers[-1] == "is.workflow.actions.showresult"
    assert "WFInput" not in fields[-1]
    result = fields[-1]["Text"]
    assert result["WFSerializationType"] == "WFTextTokenString"
    check_output(result, fields[7], "")


if __name__ == "__main__":
    check_workflow()
    check_workflow(as_text=True)
    assert workflow("https://example.com", 32)["WFWorkflowName"] == "本月流量"
    try:
        workflow("https://example.com", 33)
    except ValueError:
        pass
    else:
        raise AssertionError("PNG shortcuts have a 32-port limit")
    print("PASS PNG and text workflow structure, key isolation, blank handling and result binding")
