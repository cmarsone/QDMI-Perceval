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

"""Exercise the installed shared library through its actual C ABI without HTTP."""

from __future__ import annotations

import ctypes as ct
import json
from typing import TYPE_CHECKING

import pytest

from perceval.qdmi import PCVL_QDMI_LIBRARY_PATH

if TYPE_CHECKING:
    from collections.abc import Callable, Iterator

CUSTOM1 = 999999995
JOB_PARAMETER_SHOTSNUM = 2
JOB_PROPERTY_SHOTSNUM = 3
JOB_PROPERTY_PROGRAMSNUM = 5
ERROR_OUTOFRANGE = -6
ERROR_INVALIDARGUMENT = -7
ERROR_BADSTATE = -10
PROFILE = {
    "version": 1,
    "encoding": "dual_rail",
    "mode_count": 4,
    "qubits": [{"index": 7, "modes": [0, 1]}, {"index": 12, "modes": [2, 3]}],
    "operations": [{"name": "rz", "qubits_num": 1, "parameters_num": 1, "sites": [[7], [12]]}],
}


@pytest.fixture(scope="module")
def native() -> ct.CDLL:
    """Load the packaged library and declare its C signatures.

    Returns:
        The actual installed native shared library.
    """
    library = ct.CDLL(str(PCVL_QDMI_LIBRARY_PATH))
    signatures = {
        "device_initialize": ([], ct.c_int),
        "device_finalize": ([], ct.c_int),
        "device_session_alloc": ([ct.POINTER(ct.c_void_p)], ct.c_int),
        "device_session_free": ([ct.c_void_p], None),
        "device_session_init": ([ct.c_void_p], ct.c_int),
        "device_session_set_parameter": ([ct.c_void_p, ct.c_int, ct.c_size_t, ct.c_void_p], ct.c_int),
        "device_session_query_device_property": (
            [ct.c_void_p, ct.c_int, ct.c_size_t, ct.c_void_p, ct.POINTER(ct.c_size_t)],
            ct.c_int,
        ),
        "device_session_query_site_property": (
            [ct.c_void_p, ct.c_void_p, ct.c_int, ct.c_size_t, ct.c_void_p, ct.POINTER(ct.c_size_t)],
            ct.c_int,
        ),
        "device_session_query_operation_property": (
            [
                ct.c_void_p,
                ct.c_void_p,
                ct.c_size_t,
                ct.c_void_p,
                ct.c_size_t,
                ct.c_void_p,
                ct.c_int,
                ct.c_size_t,
                ct.c_void_p,
                ct.POINTER(ct.c_size_t),
            ],
            ct.c_int,
        ),
        "device_session_create_device_job": ([ct.c_void_p, ct.POINTER(ct.c_void_p)], ct.c_int),
        "device_job_free": ([ct.c_void_p], None),
        "device_job_set_parameter": ([ct.c_void_p, ct.c_int, ct.c_size_t, ct.c_void_p], ct.c_int),
        "device_job_set_programs": (
            [ct.c_void_p, ct.c_int, ct.c_size_t, ct.POINTER(ct.c_size_t), ct.POINTER(ct.c_void_p)],
            ct.c_int,
        ),
        "device_job_get_program": (
            [ct.c_void_p, ct.c_size_t, ct.c_size_t, ct.c_void_p, ct.POINTER(ct.c_size_t)],
            ct.c_int,
        ),
        "device_job_get_results": (
            [ct.c_void_p, ct.c_size_t, ct.c_int, ct.c_size_t, ct.c_void_p, ct.POINTER(ct.c_size_t)],
            ct.c_int,
        ),
        "device_job_query_property": (
            [ct.c_void_p, ct.c_int, ct.c_size_t, ct.c_void_p, ct.POINTER(ct.c_size_t)],
            ct.c_int,
        ),
    }
    for name, (arguments, result) in signatures.items():
        function = getattr(library, "PCVL_QDMI_" + name)
        function.argtypes = arguments
        function.restype = result
    return library


@pytest.fixture
def session(native: ct.CDLL) -> Iterator[ct.c_void_p]:
    """Create a local-profile session without HTTP.

    Yields:
        An initialized native session owned by this fixture.
    """
    assert native.PCVL_QDMI_device_initialize() == 0
    handle = ct.c_void_p()
    try:
        assert native.PCVL_QDMI_device_session_alloc(ct.byref(handle)) == 0
        for parameter, value in (
            (0, b"https://no-network.invalid"),
            (1, b"local-wheel-test-token"),
            (CUSTOM1, b"local:wheel-test"),
            (CUSTOM1 + 1, json.dumps(PROFILE).encode()),
        ):
            assert native.PCVL_QDMI_device_session_set_parameter(handle, parameter, len(value), value) == 0
        assert native.PCVL_QDMI_device_session_init(handle) == 0
        yield handle
    finally:
        native.PCVL_QDMI_device_session_free(handle)
        assert native.PCVL_QDMI_device_finalize() == 0


def read_bytes(function: Callable[..., int], *arguments: object) -> bytes:
    """Read a variable-size property using the two-call C ABI contract.

    Returns:
        The exact bytes written by the native getter.
    """
    size = ct.c_size_t()
    assert function(*arguments, 0, None, ct.byref(size)) == 0
    buffer = ct.create_string_buffer(size.value)
    assert function(*arguments, size.value, buffer, None) == 0
    return buffer.raw


def test_native_library_exports_the_complete_device_interface(native: ct.CDLL) -> None:
    """Distribution smoke check includes entry points not used by the local flow."""
    for name in (
        "device_job_submit",
        "device_job_cancel",
        "device_job_check",
        "device_job_wait",
        "device_job_get_program_status",
        "device_session_retrieve_device_job_by_id",
    ):
        assert getattr(native, "PCVL_QDMI_" + name)
    with pytest.raises(AttributeError):
        _ = native.PCVL_QDMI_test_set_runtime


def test_native_local_profile_exposes_logical_sites_and_operations(native: ct.CDLL, session: ct.c_void_p) -> None:
    """Verify real pointer/size layouts and logical metadata from the wheel."""
    query = native.PCVL_QDMI_device_session_query_device_property
    count = ct.c_size_t()
    assert query(session, 4, ct.sizeof(count), ct.byref(count), None) == 0
    assert count.value == 2
    raw_sites = read_bytes(query, session, 5)
    sites = (ct.c_void_p * 2).from_buffer_copy(raw_sites)
    for site, expected in zip(sites, (7, 12), strict=True):
        index = ct.c_size_t()
        assert (
            native.PCVL_QDMI_device_session_query_site_property(
                session, site, 0, ct.sizeof(index), ct.byref(index), None
            )
            == 0
        )
        assert index.value == expected
    operations = (ct.c_void_p * 1).from_buffer_copy(read_bytes(query, session, 6))
    name = read_bytes(
        native.PCVL_QDMI_device_session_query_operation_property, session, operations[0], 0, None, 0, None, 0
    )
    assert name == b"rz\0"


def test_native_job_parameters_round_trip_without_submission(native: ct.CDLL, session: ct.c_void_p) -> None:
    """Exercise the library's JSON parser and scalar ABI, without sending a job."""
    job = ct.c_void_p()
    assert native.PCVL_QDMI_device_session_create_device_job(session, ct.byref(job)) == 0
    try:
        program = json.dumps({"pcvl_version": "1.0.0", "payload": {"command": "sample_count"}}).encode()
        program_buffer = ct.create_string_buffer(program)
        sizes = (ct.c_size_t * 1)(ct.sizeof(program_buffer))
        programs = (ct.c_void_p * 1)(ct.cast(program_buffer, ct.c_void_p))
        assert native.PCVL_QDMI_device_job_set_programs(job, CUSTOM1, 1, sizes, programs) == 0

        program_count = read_bytes(native.PCVL_QDMI_device_job_query_property, job, JOB_PROPERTY_PROGRAMSNUM)
        assert ct.c_size_t.from_buffer_copy(program_count).value == 1
        assert read_bytes(native.PCVL_QDMI_device_job_get_program, job, 0) == program + b"\0"
        assert native.PCVL_QDMI_device_job_get_results(job, 1, CUSTOM1, 0, None, None) == ERROR_OUTOFRANGE
        assert native.PCVL_QDMI_device_job_get_results(job, 0, CUSTOM1, 0, None, None) == ERROR_BADSTATE

        shots = ct.c_size_t(37)
        assert native.PCVL_QDMI_device_job_set_parameter(job, JOB_PARAMETER_SHOTSNUM, ct.sizeof(shots), ct.byref(shots)) == 0
        actual = ct.c_size_t()
        required = ct.c_size_t()
        assert (
            native.PCVL_QDMI_device_job_query_property(
                job, JOB_PROPERTY_SHOTSNUM, ct.sizeof(actual), ct.byref(actual), ct.byref(required)
            )
            == 0
        )
        assert actual.value == 37
        assert required.value == ct.sizeof(ct.c_size_t)
        assert (
            native.PCVL_QDMI_device_job_set_parameter(job, JOB_PARAMETER_SHOTSNUM, ct.sizeof(shots) - 1, ct.byref(shots))
            == ERROR_INVALIDARGUMENT
        )
    finally:
        native.PCVL_QDMI_device_job_free(job)
