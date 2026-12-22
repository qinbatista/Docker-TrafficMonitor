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


def check_workflow():
    origin = "https://example.com:8443"
    data = plistlib.dumps(workflow(origin, 9), fmt=plistlib.FMT_BINARY)
    actions = plistlib.loads(data)["WFWorkflowActions"]
    fields = [action["WFWorkflowActionParameters"] for action in actions]
    identifiers = [action["WFWorkflowActionIdentifier"] for action in actions]
    assert len(set(f["UUID"] for f in fields)) == len(fields) == 13
    assert fields[0]["WFGetFilePath"] == "TrafficMonitor/api-key.txt"
    assert fields[0]["WFShowFilePicker"] is False and fields[0]["WFFileErrorIfNotFound"] is False
    for i in (1, 7):
        assert identifiers[i] == "is.workflow.actions.detect.text"
        assert fields[i]["WFInput"]["Value"]["OutputUUID"] == fields[i - 1]["UUID"]
        check_empty_branch(actions, i + 1, fields[i])
    request = fields[6]
    assert identifiers[6] == "is.workflow.actions.downloadurl" and request["WFHTTPMethod"] == "GET"
    assert request["WFURL"]["Value"]["string"] == origin + "/v1/month?format=text&limit=9"
    header, = request["WFHTTPHeaders"]["Value"]["WFDictionaryFieldValueItems"]
    assert header["WFKey"]["Value"]["string"] == "Authorization"
    check_output(header["WFValue"], fields[1], "Bearer ")
    assert identifiers[-1] == "is.workflow.actions.previewdocument"
    preview = fields[-1]["WFInput"]
    assert preview["WFSerializationType"] == "WFTextTokenAttachment"
    assert preview["Value"]["Type"] == "ActionOutput" and preview["Value"]["OutputUUID"] == fields[7]["UUID"]
    assert "Text" not in fields[-1]


if __name__ == "__main__":
    check_workflow()
    print("PASS workflow structure, key isolation, blank handling and result binding")
