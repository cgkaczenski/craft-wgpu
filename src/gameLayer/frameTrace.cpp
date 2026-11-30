#include <frameTrace.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace frameTrace
{
	namespace
	{
		struct Row
		{
			float wall = 0;
			float gpu = -1;
			float parts[partCount] = {};
			uint32_t counts[countCount] = {};
			bool far = false;
			bool placed = false;
			double x = 0, y = 0, z = 0;
			float yaw = 0, pitch = 0;
			static constexpr int maxGroups = 32;
			float groups[maxGroups];
			int64_t marks[markCount] = {};
			uint64_t gpuFirst = 0, gpuLast = 0;
			Row() { for (float &g : groups) { g = -1; } }
		};

		const char *const partNames[partCount] =
			{ "acquire", "server messages", "lights", "chunk system", "upload", "rendering", "imgui", "present" };
		const char *const countNames[countCount] =
			{ "chunks received", "faces uploaded", "chunks uploaded", "arena grows", "chunks visible", "faces drawn",
			"half-detail faces", "transparent faces drawn", "turf tops drawn", "draw calls" };
		const char *const markNames[markCount] = { "frame start", "acquired", "submitted", "presented" };

		struct State
		{
			bool enabled = false;
			std::string path;
			std::vector<Row> rows;
			Row now;
			std::chrono::steady_clock::time_point last = {};
			bool started = false;
			std::chrono::steady_clock::time_point begun[partCount] = {};
			std::vector<std::string> groupNames;
		};

		State &state()
		{
			static State s = []()
			{
				State s;
				if (const char *env = std::getenv("OURCRAFT_FRAME_TRACE"); env && *env)
				{
					s.enabled = true;
					s.path = env;
					s.rows.reserve(1 << 16);
				}
				return s;
			}();
			return s;
		}

		void write()
		{
			State &s = state();
			if (!s.enabled) { return; }
			FILE *f = std::fopen(s.path.c_str(), "w");
			if (!f) { std::cerr << "frame trace: can't write " << s.path << "\n"; return; }
			std::fprintf(f, "frame,wall ms,gpu ms,far redraw,x,y,z,yaw,pitch");
			for (const char *n : partNames) { std::fprintf(f, ",%s ms", n); }
			for (const char *n : countNames) { std::fprintf(f, ",%s", n); }
			for (const std::string &n : s.groupNames) { std::fprintf(f, ",gpu %s ms", n.c_str()); }
			for (const char *n : markNames) { std::fprintf(f, ",%s ns", n); }
			std::fprintf(f, ",gpu first tick,gpu last tick");
			std::fprintf(f, "\n");
			for (size_t i = 0; i < s.rows.size(); i++)
			{
				const Row &r = s.rows[i];
				std::fprintf(f, "%zu,%.4f,%.4f,%d", i, r.wall, r.gpu, r.far ? 1 : 0);
				if (r.placed) { std::fprintf(f, ",%.2f,%.2f,%.2f,%.1f,%.1f", r.x, r.y, r.z, r.yaw, r.pitch); }
				else { std::fprintf(f, ",,,,,"); }
				for (float p : r.parts) { std::fprintf(f, ",%.4f", p); }
				for (uint32_t c : r.counts) { std::fprintf(f, ",%u", c); }
				for (size_t g = 0; g < s.groupNames.size(); g++) { std::fprintf(f, ",%.4f", r.groups[g]); }
				for (int64_t m : r.marks) { std::fprintf(f, ",%lld", (long long)m); }
				std::fprintf(f, ",%llu,%llu", (unsigned long long)r.gpuFirst, (unsigned long long)r.gpuLast);
				std::fprintf(f, "\n");
			}
			std::fclose(f);
			std::cout << "frame trace (O16): " << s.rows.size() << " frames written to " << s.path << "\n";
		}
	}

	bool on() { return state().enabled; }

	void markAt(Mark m, std::chrono::steady_clock::time_point t)
	{
		State &s = state();
		if (!s.enabled) { return; }
		s.now.marks[m] = std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
	}

	void mark(Mark m)
	{
		if (state().enabled) { markAt(m, std::chrono::steady_clock::now()); }
	}

	void gpuSpan(uint64_t frame, uint64_t firstTick, uint64_t lastTick)
	{
		State &s = state();
		if (!s.enabled) { return; }
		Row *row = frame < s.rows.size() ? &s.rows[frame] : (frame == s.rows.size() ? &s.now : nullptr);
		if (row) { row->gpuFirst = firstTick; row->gpuLast = lastTick; }
	}

	void add(Part part, double ms)
	{
		State &s = state();
		if (s.enabled) { s.now.parts[part] += (float)ms; }
	}

	void begin(Part part)
	{
		State &s = state();
		if (s.enabled) { s.begun[part] = std::chrono::steady_clock::now(); }
	}

	void end(Part part)
	{
		State &s = state();
		if (!s.enabled || s.begun[part] == std::chrono::steady_clock::time_point{}) { return; }
		s.now.parts[part] += std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - s.begun[part]).count();
		s.begun[part] = {};
	}

	void count(Count what, uint64_t n)
	{
		State &s = state();
		if (s.enabled) { s.now.counts[what] += (uint32_t)n; }
	}

	void farRedraw(bool redrawn)
	{
		State &s = state();
		if (s.enabled) { s.now.far = s.now.far || redrawn; }
	}

	void camera(double x, double y, double z, float yaw, float pitch)
	{
		State &s = state();
		if (!s.enabled) { return; }
		s.now.placed = true;
		s.now.x = x;
		s.now.y = y;
		s.now.z = z;
		s.now.yaw = yaw;
		s.now.pitch = pitch;
	}

	uint64_t frameIndex() { return state().rows.size(); }

	void gpuFrame(uint64_t frame, double ms)
	{
		State &s = state();
		if (!s.enabled) { return; }
		if (frame < s.rows.size()) { s.rows[frame].gpu = (float)ms; }
		else if (frame == s.rows.size()) { s.now.gpu = (float)ms; }
	}

	void gpuPass(uint64_t frame, const char *group, double ms)
	{
		State &s = state();
		if (!s.enabled || !group) { return; }
		size_t g = 0;
		while (g < s.groupNames.size() && s.groupNames[g] != group) { g++; }
		if (g == s.groupNames.size())
		{
			if (g >= (size_t)Row::maxGroups) { return; }
			s.groupNames.push_back(group);
		}
		Row *row = frame < s.rows.size() ? &s.rows[frame] : (frame == s.rows.size() ? &s.now : nullptr);
		if (row) { row->groups[g] = (float)ms; }
	}

	void endFrame()
	{
		State &s = state();
		if (!s.enabled) { return; }
		const auto t = std::chrono::steady_clock::now();
		if (!s.started)
		{
			s.started = true;
			std::atexit(write);
		}
		else
		{
			s.now.wall = std::chrono::duration<float, std::milli>(t - s.last).count();
		}
		s.last = t;
		s.rows.push_back(s.now);
		s.now = Row{};
	}
}
