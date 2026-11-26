# SPDX-License-Identifier: GPL-2.0
#
# Generates JSON from KUnit results according to
# KernelCI spec: https://github.com/kernelci/kernelci-doc/wiki/Test-API
#
# Copyright (C) 2020, Google LLC.
# Author: Heidi Fahim <heidifahim@google.com>

from dataclasses import dataclass
import json
import re
from typing import Any, Dict

from kunit_parser import Test, TestStatus

@dataclass
class Metadata:
	"""Stores metadata about this run to include in get_json_result()."""
	arch: str = ''
	def_config: str = ''
	build_dir: str = ''

JsonObj = Dict[str, Any]

_status_map: Dict[TestStatus, str] = {
	TestStatus.SUCCESS: "PASS",
	TestStatus.SKIPPED: "SKIP",
	TestStatus.TEST_CRASHED: "ERROR",
}

def _get_group_json(test: Test, common_fields: JsonObj,
		first_duration: float = None) -> JsonObj:
	sub_groups = []  # List[JsonObj]
	test_cases = []  # List[JsonObj]
	first_child_duration = _get_duration(test)
	if first_child_duration is None:
		first_child_duration = first_duration

	for subtest in test.subtests:
		if subtest.subtests:
			sub_group = _get_group_json(subtest, common_fields,
						   first_child_duration)
			sub_groups.append(sub_group)
			first_child_duration = None
			continue
		status = _status_map.get(subtest.status, "FAIL")
		case = {"name": subtest.name, "status": status}
		duration = _get_duration(subtest)
		if duration is None:
			duration = first_child_duration
		if duration is not None:
			case["duration"] = duration
		test_cases.append(case)
		first_child_duration = None

	test_counts = test.counts
	counts_json = {
		"tests": test_counts.total(),
		"passed": test_counts.passed,
		"failed": test_counts.failed,
		"crashed": test_counts.crashed,
		"skipped": test_counts.skipped,
		"errors": test_counts.errors,
	}
	test_group = {
		"name": test.name,
		"sub_groups": sub_groups,
		"test_cases": test_cases,
		"misc": counts_json
	}
	test_group.update(common_fields)
	return test_group

def _get_duration(test: Test) -> float:
	for line in test.log:
		match = re.fullmatch(r"\s*# .*: case duration: (\d+) ns\s*", line)
		if match:
			return int(match[1]) / 1_000_000_000
	return None

def get_json_result(test: Test, metadata: Metadata) -> str:
	common_fields = {
		"arch": metadata.arch,
		"defconfig": metadata.def_config,
		"build_environment": metadata.build_dir,
		"lab_name": None,
		"kernel": None,
		"job": None,
		"git_branch": "kselftest",
	}

	test_group = _get_group_json(test, common_fields)
	test_group["name"] = "KUnit Test Group"
	return json.dumps(test_group, indent=4)
