// SPDX-License-Identifier: Apache-2.0

#include "freebsd/sensors.hpp"

#include <gtest/gtest.h>

namespace {
	using namespace Cpu::Sensors;

	struct Sysctls {
		std::map<std::string, int> values;

		auto operator()(const std::string& name) const -> std::optional<int> {
			if (auto it = values.find(name); it != values.end()) return it->second;
			return std::nullopt;
		}
	};

	TEST(freebsd_sensors, decikelvin) {
		EXPECT_EQ(celsius(3731), 100);
		EXPECT_EQ(celsius(3231), 50);
		EXPECT_EQ(celsius(3235), 50);
		EXPECT_EQ(celsius(3236), 51);
		EXPECT_EQ(celsius(2731), 0);
		EXPECT_FALSE(celsius(-1));
		EXPECT_FALSE(celsius(0));
		EXPECT_FALSE(celsius(std::nullopt));
	}

	TEST(freebsd_sensors, sparse_cores_and_node_peaks) {
		const Sysctls read{{
			{"dev.cpu.1.temperature", 3231}, {"dev.cpu.1.%domain", 0},
			{"dev.cpu.2.temperature", 3331}, {"dev.cpu.2.%domain", 0},
			{"dev.cpu.4.temperature", 3131}, {"dev.cpu.4.%domain", 2},
			{"dev.cpu.1.coretemp.tjmax", 3781},
			{"dev.cpu.2.coretemp.tjmax", 3731},
			{"dev.cpu.4.coretemp.tjmax", 2731},
		}};
		const auto sources = discover(5, read);
		EXPECT_EQ(sources.tjmax, 100);
		const auto temps = sample(sources, "Auto", read);
		EXPECT_EQ(temps.cpu, 50);
		EXPECT_EQ(temps.cores, (std::vector<std::optional<int>>{std::nullopt, 50, 60, std::nullopt, 40}));
		EXPECT_EQ(temps.node_max, (std::map<int, int>{{0, 60}, {2, 40}}));
		EXPECT_EQ(sample(sources, "Core max", read).cpu, 60);
		EXPECT_EQ(sample(sources, "Node 2 max", read).cpu, 40);
		EXPECT_EQ(sample(sources, "dev.cpu.2.temperature", read).cpu, 60);
	}

	TEST(freebsd_sensors, missing_or_disappearing_sensors) {
		Sysctls read;
		const auto empty = discover(2, read);
		EXPECT_EQ(empty.choices, std::vector<std::string>{"Auto"});
		EXPECT_FALSE(sample(empty, "Auto", read).cpu);

		read.values = {
			{"dev.cpu.0.temperature", 3231}, {"dev.cpu.0.%domain", 0},
			{"dev.cpu.1.temperature", 3331}, {"dev.cpu.1.%domain", 1},
		};
		const auto sources = discover(2, read);
		EXPECT_EQ(sources.tjmax, 0);
		read.values.erase("dev.cpu.0.temperature");
		EXPECT_FALSE(sample(sources, "dev.cpu.0.temperature", read).cpu);
		EXPECT_FALSE(sample(sources, "Node 0 max", read).cpu);
		EXPECT_EQ(sample(sources, "Auto", read).cpu, 60);
		read.values.clear();
		EXPECT_FALSE(sample(sources, "Core max", read).cpu);
	}

	TEST(freebsd_sensors, acpi_zones) {
		Sysctls read{{
			{"hw.acpi.thermal.tz0.temperature", 3031},
			{"hw.acpi.thermal.tz1.temperature", 3131},
		}};
		const auto zones = discover(2, read);
		EXPECT_TRUE(zones.cores.empty());
		EXPECT_EQ(sample(zones, "Auto", read).cpu, 30);
		EXPECT_EQ(sample(zones, "ACPI tz1", read).cpu, 40);

		auto sparse = read;
		sparse.values.erase("hw.acpi.thermal.tz0.temperature");
		EXPECT_FALSE(sample(zones, "ACPI tz0", sparse).cpu);
		EXPECT_EQ(sample(zones, "Auto", sparse).cpu, 40);
		const auto remaining = discover(2, sparse);
		EXPECT_EQ(remaining.choices, (std::vector<std::string>{"Auto", "ACPI tz1"}));
		EXPECT_EQ(sample(remaining, "Auto", sparse).cpu, 40);

		read.values["dev.cpu.1.temperature"] = 3231;
		const auto mixed = discover(2, read);
		EXPECT_EQ(sample(mixed, "Auto", read).cpu, 30);
		EXPECT_EQ(sample(mixed, "Core average", read).cpu, 50);
		EXPECT_EQ(sample(mixed, "unknown", read).cpu, 30);
	}

	TEST(freebsd_sensors, hidden_cores_read_only_required_sensors) {
		Sysctls read{{
			{"dev.cpu.0.temperature", 3231}, {"dev.cpu.0.%domain", 0},
			{"dev.cpu.1.temperature", 3331}, {"dev.cpu.1.%domain", 0},
			{"dev.cpu.2.temperature", 3131}, {"dev.cpu.2.%domain", 1},
			{"hw.acpi.thermal.tz0.temperature", 3031},
			{"hw.acpi.thermal.tz1.temperature", 3081},
		}};
		const auto sources = discover(3, read);
		const auto check = [&](const std::string& choice, std::optional<int> expected, int reads) {
			SCOPED_TRACE(choice);
			int calls = 0;
			const auto count_read = [&](const std::string& name) {
				++calls;
				return read(name);
			};
			EXPECT_EQ(sample(sources, choice, count_read, false).cpu, expected);
			EXPECT_EQ(calls, reads);
		};

		check("Auto", 30, 1);
		check("dev.cpu.0.temperature", 50, 1);
		check("ACPI tz1", 35, 1);
		check("Node 0 max", 60, 2);
		check("Core average", 50, 3);
		read.values.erase("hw.acpi.thermal.tz0.temperature");
		check("ACPI tz0", std::nullopt, 1);
		check("Auto", 35, 2);
		read.values.erase("hw.acpi.thermal.tz1.temperature");
		check("Auto", 50, 5);
	}
}
