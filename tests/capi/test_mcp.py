# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
"""`musacad --mcp`, started as an AI tool starts it: JSON lines on standard input and output."""

import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "..", "bindings", "python"))
import musacad  # noqa: E402
from live_server import Server  # noqa: E402

APP = os.environ.get("MUSACAD_APP")


class Mcp:
    def __init__(self, *arguments, runtime=None):
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
        if runtime is not None:
            env["XDG_RUNTIME_DIR"] = runtime
        self.process = subprocess.Popen([APP, "--mcp", *arguments], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, text=True, env=env)
        self._id = 0

    def request(self, method, **params):
        self._id += 1
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self._id, "method": method, "params": params}) + "\n")
        self.process.stdin.flush()
        line = self.process.stdout.readline()
        answer = json.loads(line)
        assert answer["id"] == self._id, answer
        return answer

    def notify(self, method):
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method}) + "\n")
        self.process.stdin.flush()

    def tool(self, name, **arguments):
        return self.request("tools/call", name=name, arguments=arguments)["result"]

    def start(self):
        got = self.request("initialize", protocolVersion="2025-06-18", capabilities={}, clientInfo={"name": "test", "version": "1"})
        self.notify("notifications/initialized")
        return got["result"]

    def close(self):
        self.process.stdin.close()
        self.process.wait(timeout=10)
        self.process.stdout.close()
        self.process.stderr.close()

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        self.close()


@unittest.skipUnless(APP and os.environ.get("MUSACAD_LIVE_TEST_SERVER"), "no program to test")
class McpServer(unittest.TestCase):
    def test_the_handshake_and_the_tools(self):
        with Server() as server, Mcp(runtime=server.runtime) as mcp:
            result = mcp.start()
            self.assertEqual(result["protocolVersion"], "2025-06-18")
            self.assertEqual(result["serverInfo"]["name"], "musacad")
            self.assertIn("tools", result["capabilities"])
            self.assertIn("resources", result["capabilities"])
            tools = {t["name"]: t for t in mcp.request("tools/list")["result"]["tools"]}
            for name in ("musacad_edit", "musacad_list_objects", "musacad_run_command", "musacad_save"):
                self.assertIn(name, tools)
            for tool in tools.values():
                self.assertEqual(tool["inputSchema"]["type"], "object")
                self.assertIn("readOnlyHint", tool["annotations"])
            self.assertTrue(tools["musacad_list_objects"]["annotations"]["readOnlyHint"])
            self.assertFalse(tools["musacad_edit"]["annotations"]["readOnlyHint"])
            self.assertEqual(mcp.request("ping")["result"], {})
            self.assertEqual(mcp.request("nope")["error"]["code"], -32601)

    def test_an_older_protocol_version_is_answered_in_kind(self):
        with Server() as server, Mcp(runtime=server.runtime) as mcp:
            got = mcp.request("initialize", protocolVersion="2024-11-05", capabilities={}, clientInfo={})
            self.assertEqual(got["result"]["protocolVersion"], "2024-11-05")

    def test_drawing_through_the_running_program(self):
        with Server() as server, Mcp(runtime=server.runtime) as mcp:
            mcp.start()
            made = mcp.tool("musacad_edit", ops=[
                {"op": "layer", "name": "CUT", "color": 16711680},
                {"op": "circle", "center": [5, 5], "radius": 2, "layer": "CUT", "as": "hole"},
                {"op": "line", "start": [0, 0], "end": [10, 0]}])
            self.assertFalse(made["isError"])
            self.assertEqual(len(made["structuredContent"]["created"]), 2)
            listed = mcp.tool("musacad_list_objects", types=["circle"])
            objects = listed["structuredContent"]["objects"]
            self.assertEqual([o["layer"] for o in objects], ["CUT"])
            info = mcp.tool("musacad_drawing_info")["structuredContent"]
            self.assertEqual(info["objects"], 2)
            self.assertEqual(json.loads(mcp.tool("musacad_drawing_info")["content"][0]["text"])["objects"], 2)

    def test_a_failed_edit_is_a_result_the_model_can_read(self):
        with Server() as server, Mcp(runtime=server.runtime) as mcp:
            mcp.start()
            result = mcp.tool("musacad_edit", ops=[{"op": "line", "start": [0, 0], "end": [1, 1], "layer": "NOPE"}])
            self.assertTrue(result["isError"])
            self.assertIn("NOPE", result["content"][0]["text"])
            self.assertEqual(mcp.tool("musacad_drawing_info")["structuredContent"]["objects"], 0)

    def test_resources(self):
        with Server() as server, Mcp(runtime=server.runtime) as mcp:
            mcp.start()
            uris = [r["uri"] for r in mcp.request("resources/list")["result"]["resources"]]
            self.assertEqual(sorted(uris), ["musacad://blocks", "musacad://drawing", "musacad://layers"])
            layers = json.loads(mcp.request("resources/read", uri="musacad://layers")["result"]["contents"][0]["text"])
            self.assertEqual(layers["layers"][0]["name"], "0")
            self.assertIn("error", mcp.request("resources/read", uri="musacad://nothing"))

    def test_read_only_offers_only_the_tools_that_read(self):
        with Server() as server, Mcp("--read-only", runtime=server.runtime) as mcp:
            mcp.start()
            names = [t["name"] for t in mcp.request("tools/list")["result"]["tools"]]
            self.assertIn("musacad_list_objects", names)
            self.assertNotIn("musacad_edit", names)
            self.assertTrue(mcp.tool("musacad_edit", ops=[])["isError"])

    def test_no_musa_cad_is_an_error_that_says_what_to_do(self):
        with tempfile.TemporaryDirectory() as empty, Mcp(runtime=empty) as mcp:
            mcp.start()  # the tool is still there to be started
            result = mcp.tool("musacad_drawing_info")
            self.assertTrue(result["isError"])
            self.assertIn("Options", result["content"][0]["text"])

    def test_a_file_without_musa_cad(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "plate.dxf")
            with Server() as server, musacad.connect() as d:  # a file to start from
                d.save(path)
            with Mcp(path, runtime=folder) as mcp:
                mcp.start()
                mcp.tool("musacad_edit", ops=[{"op": "circle", "center": [0, 0], "radius": 4}])
                self.assertEqual(mcp.tool("musacad_drawing_info")["structuredContent"]["objects"], 1)
                self.assertTrue(mcp.tool("musacad_run_command", text="LINE")["isError"])
                self.assertFalse(mcp.tool("musacad_save", path=path)["isError"])
            with Mcp(path, "--read-only", runtime=folder) as again:
                again.start()
                listed = again.tool("musacad_list_objects")["structuredContent"]["objects"]
                self.assertEqual([o["radius"] for o in listed], [4.0])

    def test_a_missing_file_stops_with_a_message(self):
        process = subprocess.run([APP, "--mcp", "/no/such/file.dxf"], input="", capture_output=True, text=True,
                                 env=dict(os.environ, QT_QPA_PLATFORM="offscreen"))
        self.assertEqual(process.returncode, 2)
        self.assertEqual(process.stdout, "")
        self.assertIn("could not be opened", process.stderr)


if __name__ == "__main__":
    unittest.main()
