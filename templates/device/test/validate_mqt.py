# Copyright (c) 2024 - 2026 QDMI Maintainers
# All rights reserved.
#
# Licensed under the Apache License v2.0 with LLVM Exceptions (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# https://llvm.org/LICENSE.txt
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.
#
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Discover the installed Perceval wheel and run one job through MQT Core."""

from __future__ import annotations

import json
import os
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Thread

DEVICE_ID = "perceval.default"
PLATFORM = "sim:catalogue"
FIXTURE_TOKEN = "pcvl-loopback-fixture"
PROFILE = {
    "version": 1,
    "encoding": "dual_rail",
    "mode_count": 4,
    # Reverse declaration order to exercise the logical site-index order.
    "qubits": [{"index": 12, "modes": [2, 3]}, {"index": 7, "modes": [0, 1]}],
    "operations": [],
}
PROGRAM = {
    "pcvl_version": "1.1.0",
    "payload": {"command": "sample_count", "experiment": "local-fixture", "max_shots": 100, "max_samples": 5},
}
LEGACY_COUNTS = ":PCVL:BSCount:{|1,0,0,1>=2;|0,1,1,0>=3}"


def main() -> None:
    """Run the smoke test using only a local HTTP server and installed packages."""
    requests: list[tuple[str, str, str | None]] = []
    submissions: list[dict] = []

    class Handler(BaseHTTPRequestHandler):
        timeout = 5

        def send_json(self, status: int, value: dict) -> None:
            data = json.dumps(value).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_POST(self) -> None:
            requests.append(("POST", self.path, self.headers.get("Authorization")))
            if self.path != "/api/job":
                self.send_error(404)
                return
            submissions.append(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
            self.send_json(201, {"job_id": "catalogue-test"})

        def do_GET(self) -> None:
            requests.append(("GET", self.path, self.headers.get("Authorization")))
            if self.path == "/api/job/status/catalogue-test":
                self.send_json(200, {"status": "success"})
            elif self.path == "/api/job/result/catalogue-test":
                self.send_json(200, {"results": LEGACY_COUNTS})
            else:
                self.send_error(404)

        def log_message(self, format: str, *args: object) -> None:  # noqa: A002
            pass

    with TemporaryDirectory(prefix="pcvl-mqt-") as directory, HTTPServer(("127.0.0.1", 0), Handler) as server:
        # Ignore ambient driver configuration while retaining package discovery.
        config = Path(directory) / "qdmi.json"
        config.write_text('{"schema-version": 1, "qdmi": {"devices": []}}', encoding="utf-8")
        os.environ["MQT_CORE_QDMI_CONFIG_FILE"] = str(config)
        os.environ.pop("MQT_CORE_QDMI_CONFIG_JSON", None)
        os.environ.pop("MQT_CORE_QDMI_DRIVER", None)
        for key in ("HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "http_proxy", "https_proxy", "all_proxy"):
            os.environ.pop(key, None)
        os.environ["NO_PROXY"] = "127.0.0.1"
        os.environ["no_proxy"] = "127.0.0.1"

        from mqt.core.qdmi import Job, ProgramFormat  # noqa: PLC0415
        from mqt.core.qdmi.builtin_driver import open_device, registered_device_ids  # noqa: PLC0415

        assert DEVICE_ID in registered_device_ids(), "Perceval is missing from MQT Core's installed catalogues"

        thread = Thread(target=server.serve_forever)
        thread.start()
        try:
            device = open_device(
                DEVICE_ID,
                base_url=f"http://127.0.0.1:{server.server_port}",
                token=FIXTURE_TOKEN,
                custom1=PLATFORM,
                custom2=json.dumps(PROFILE),
            )
            assert device.id == DEVICE_ID
            assert device.name() == PLATFORM
            assert device.qubits_num() == 2
            assert device.supported_program_formats() == [ProgramFormat.CUSTOM1]

            program = json.dumps(PROGRAM)
            job = device.submit_job(program, ProgramFormat.CUSTOM1, num_shots=5)
            assert job.id == "catalogue-test"
            assert job.num_programs == 1
            assert job.get_program(0) == program
            assert job.wait(timeout=5)
            assert job.check() == Job.Status.DONE
            assert job.get_counts(program_index=0) == {"01": 2, "10": 3}
        finally:
            server.shutdown()
            thread.join()

    assert submissions == [{**PROGRAM, "platform_name": PLATFORM, "payload": {**PROGRAM["payload"], "max_shots": 5}}]
    assert requests == [
        ("POST", "/api/job", f"Bearer {FIXTURE_TOKEN}"),
        ("GET", "/api/job/status/catalogue-test", f"Bearer {FIXTURE_TOKEN}"),
        ("GET", "/api/job/result/catalogue-test", f"Bearer {FIXTURE_TOKEN}"),
    ]
    print("MQT Core discovered perceval.default and ran one CUSTOM1 job on loopback. Counts: {'01': 2, '10': 3}")


if __name__ == "__main__":
    main()
