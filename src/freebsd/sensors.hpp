// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>

namespace Cpu::Sensors {
	// FreeBSD reports temperatures in tenths of a kelvin, with 0 C at 2731.
	inline auto celsius(std::optional<int> raw) -> std::optional<int> {
		if (not raw or *raw <= 0) return std::nullopt;
		return std::lround((*raw - 2731) / 10.0);
	}

	struct Core {
		std::string name;
		int node = -1;
	};

	struct Sources {
		std::vector<Core> cores;
		std::map<int, std::string> nodes;
		std::vector<std::pair<std::string, std::string>> zones;
		std::vector<std::string> choices{"Auto"};
		int tjmax = 0;
	};

	inline auto discover(int count, const auto& read) -> Sources {
		Sources sources;
		sources.cores.resize(count);
		for (int i = 0; i < count; ++i) {
			const auto name = fmt::format("dev.cpu.{}.temperature", i);
			if (not celsius(read(name))) continue;

			// Keep the kernel CPU indices even if some CPUs have no sensor.
			const int node = read(fmt::format("dev.cpu.{}.%domain", i)).value_or(-1);
			sources.cores[i] = {name, node};
			if (node >= 0 and not sources.nodes.contains(node))
				sources.nodes.emplace(node, fmt::format("Node {} max", node));
			const auto limit = celsius(read(fmt::format("dev.cpu.{}.coretemp.tjmax", i)));
			if (limit and *limit > 0 and (sources.tjmax == 0 or *limit < sources.tjmax))
				sources.tjmax = *limit;
		}

		if (std::ranges::any_of(sources.cores, [](const Core& core) { return not core.name.empty(); })) {
			sources.choices.emplace_back("Core max");
			sources.choices.emplace_back("Core average");
			if (sources.nodes.size() > 1) {
				for (const auto& [id, label] : sources.nodes) sources.choices.push_back(label);
			}
			for (const auto& core : sources.cores) {
				if (not core.name.empty()) sources.choices.push_back(core.name);
			}
		} else {
			sources.cores.clear();
		}

		// Zone numbers can have gaps. Bound the startup probe and keep only readable zones.
		constexpr int zone_limit = 64;
		for (int i = 0; i < zone_limit; ++i) {
			const auto name = fmt::format("hw.acpi.thermal.tz{}.temperature", i);
			if (not celsius(read(name))) continue;
			sources.choices.push_back(fmt::format("ACPI tz{}", i));
			sources.zones.emplace_back(name, sources.choices.back());
		}
		return sources;
	}

	struct Sample {
		std::optional<int> cpu;
		std::vector<std::optional<int>> cores;
		std::map<int, int> node_max;
	};

	inline auto sample(const Sources& sources, const std::string& choice, const auto& read, bool show_cores = true) -> Sample {
		Sample result;
		const bool automatic = choice == "Auto" or std::ranges::find(sources.choices, choice) == sources.choices.end();

		// Only Auto falls back to another reading if a discovered sensor goes offline.
		if (automatic or choice.starts_with("ACPI ")) {
			for (const auto& [name, label] : sources.zones) {
				if (not automatic and choice != label) continue;
				result.cpu = celsius(read(name));
				if (result.cpu or not automatic) break;
			}
			if (not show_cores and (result.cpu or not automatic)) return result;
		}

		// A coretemp read can migrate the caller to the target CPU. Avoid unrelated reads.
		const bool by_node = not automatic and choice.starts_with("Node ");
		int selected_node = -1;
		if (by_node) {
			for (const auto& [id, label] : sources.nodes) {
				if (label == choice) selected_node = id;
			}
		}
		const bool by_core = not automatic and choice.starts_with("dev.cpu.");
		if (show_cores) result.cores.resize(sources.cores.size());
		int count = 0;
		long long sum = 0;
		std::optional<int> hottest;
		for (std::size_t i = 0; i < sources.cores.size(); ++i) {
			const auto& core = sources.cores[i];
			if (core.name.empty()) continue;
			if (not show_cores and by_core and core.name != choice) continue;
			if (not show_cores and by_node and core.node != selected_node) continue;
			const auto temp = celsius(read(core.name));
			if (not temp) continue;
			if (show_cores) result.cores[i] = temp;
			if (core.name == choice) result.cpu = temp;
			if (not hottest or *temp > *hottest) hottest = temp;
			sum += *temp;
			++count;
			if (core.node >= 0) {
				auto [it, added] = result.node_max.try_emplace(core.node, *temp);
				if (not added) it->second = std::max(it->second, *temp);
			}
		}

		if (choice == "Core max") result.cpu = hottest;
		else if (by_node and result.node_max.contains(selected_node)) result.cpu = result.node_max.at(selected_node);
		else if (count and (choice == "Core average" or (automatic and not result.cpu)))
			result.cpu = std::lround(static_cast<double>(sum) / count);
		return result;
	}
}
