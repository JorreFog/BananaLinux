#include "kms.h"
#include "kms_retry.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
#include <xf86drm.h>
#include <xf86drmMode.h>

namespace banana
{
	static_assert(sizeof(drmModeModeInfo) == 68, "mode size");
	static_assert(kAtomicAllowModeset == DRM_MODE_ATOMIC_ALLOW_MODESET, "the retry's flag is libdrm's");
	static_assert(kAtomicNonblock == DRM_MODE_ATOMIC_NONBLOCK, "the retry drops libdrm's nonblocking flag");

	// a display failure, on the menu's log (banana-ui's stderr: logs/banana-ui.log, or /dev/kmsg for rcS's
	// --panels-on); the prefix the other display lines here use
	static void displayLog(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
	static void displayLog(const char* fmt, ...)
	{
		va_list ap;
		va_start(ap, fmt);
		fprintf(stderr, "banana-ui: display: ");
		vfprintf(stderr, fmt, ap);
		fputc('\n', stderr);
		va_end(ap);
	}

	// an errno for a libdrm call that returns -errno as well as setting errno
	static int errnoOf(int result) { return errno ? errno : (result < 0 ? -result : 0); }

	static void flipDone(int, unsigned, unsigned, unsigned, void* data)
	{
		int* pending = (int*)data;
		if (*pending > 0) (*pending)--;
	}

	// an object's property id by name (0: none)
	static uint32_t propId(int fd, uint32_t obj, uint32_t type, const char* name)
	{
		uint32_t id = 0;
		drmModeObjectProperties* props = drmModeObjectGetProperties(fd, obj, type);
		for (uint32_t i = 0; props && i < props->count_props && !id; i++)
			if (drmModePropertyRes* pr = drmModeGetProperty(fd, props->props[i]))
			{
				if (!strcmp(pr->name, name)) id = pr->prop_id;
				drmModeFreeProperty(pr);
			}
		drmModeFreeObjectProperties(props);
		return id;
	}

	// a CRTC's primary plane: the one its pictures are on now, else a primary one it can use (0: none)
	static uint32_t primaryPlane(int fd, uint32_t crtc)
	{
		drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
		drmModeRes* res = drmModeGetResources(fd);
		drmModePlaneRes* pr = drmModeGetPlaneResources(fd);
		int idx = -1;
		for (int i = 0; res && i < res->count_crtcs; i++) if (res->crtcs[i] == crtc) idx = i;
		uint32_t plane = 0, any = 0;
		for (uint32_t j = 0; pr && idx >= 0 && j < pr->count_planes; j++)
		{
			drmModePlane* pl = drmModeGetPlane(fd, pr->planes[j]);
			if (!pl) continue;
			bool mine = pl->possible_crtcs & (1u << idx), primary = false;
			if (drmModeObjectProperties* pp = drmModeObjectGetProperties(fd, pl->plane_id, DRM_MODE_OBJECT_PLANE))
			{
				for (uint32_t k = 0; k < pp->count_props; k++)
					if (drmModePropertyRes* q = drmModeGetProperty(fd, pp->props[k]))
					{
						if (!strcmp(q->name, "type") && pp->prop_values[k] == DRM_PLANE_TYPE_PRIMARY) primary = true;
						drmModeFreeProperty(q);
					}
				drmModeFreeObjectProperties(pp);
			}
			if (mine && primary && pl->crtc_id == crtc) plane = pl->plane_id;
			if (mine && primary && !any) any = pl->plane_id;
			drmModeFreePlane(pl);
		}
		if (pr) drmModeFreePlaneResources(pr);
		if (res) drmModeFreeResources(res);
		return plane ? plane : any;
	}

	// a free overlay plane the CRTC can use (none in use by anything: fb 0), for the lease: the game's frontend draws
	// its pop-ups and FPS counter there over the game (BananaFront); 0 when there is none
	static uint32_t overlayPlane(int fd, uint32_t crtc)
	{
		drmModeRes* res = drmModeGetResources(fd);
		drmModePlaneRes* pr = drmModeGetPlaneResources(fd);
		int idx = -1;
		for (int i = 0; res && i < res->count_crtcs; i++) if (res->crtcs[i] == crtc) idx = i;
		uint32_t plane = 0;
		for (uint32_t j = 0; pr && idx >= 0 && j < pr->count_planes && !plane; j++)
		{
			drmModePlane* pl = drmModeGetPlane(fd, pr->planes[j]);
			if (!pl) continue;
			bool overlay = false;
			if (drmModeObjectProperties* pp = drmModeObjectGetProperties(fd, pl->plane_id, DRM_MODE_OBJECT_PLANE))
			{
				for (uint32_t k = 0; k < pp->count_props; k++)
					if (drmModePropertyRes* q = drmModeGetProperty(fd, pp->props[k]))
					{
						if (!strcmp(q->name, "type") && pp->prop_values[k] == DRM_PLANE_TYPE_OVERLAY) overlay = true;
						drmModeFreeProperty(q);
					}
				drmModeFreeObjectProperties(pp);
			}
			if (overlay && (pl->possible_crtcs & (1u << idx)) && !pl->fb_id) plane = pl->plane_id;
			drmModeFreePlane(pl);
		}
		if (pr) drmModeFreePlaneResources(pr);
		if (res) drmModeFreeResources(res);
		return plane;
	}

	bool Display::makeBuf(Buf& b)
	{
		drm_mode_create_dumb c = {};
		c.width = W; c.height = H; c.bpp = 32;
		if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) return false;
		b.handle = c.handle; b.pitch = c.pitch; b.size = c.size;
		uint32_t handles[4] = { b.handle }, pitches[4] = { b.pitch }, offsets[4] = { 0 };
		if (drmModeAddFB2(fd, W, H, 0x34325258 /* XR24 */, handles, pitches, offsets, &b.fb, 0)) return false;
		drm_mode_map_dumb m = {};
		m.handle = b.handle;
		if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) return false;
		void* p = mmap(nullptr, b.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
		if (p == MAP_FAILED) return false;
		b.map = (uint8_t*)p;
		memset(b.map, 0, b.size);
		return true;
	}

	void Display::freeBuf(Buf& b)
	{
		if (b.map) munmap(b.map, b.size);
		if (b.fb) drmModeRmFB(fd, b.fb);
		if (b.handle) { drm_mode_destroy_dumb d = {}; d.handle = b.handle; drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d); }
		b = Buf();
	}

	bool Display::open(const std::string& top, std::string& err)
	{
		close();
		std::vector<std::string> cards;
		if (DIR* d = opendir("/dev/dri"))
		{
			while (dirent* e = readdir(d))
				if (!strncmp(e->d_name, "card", 4)) cards.push_back(std::string("/dev/dri/") + e->d_name);
			closedir(d);
		}
		std::sort(cards.begin(), cards.end());
		// the panels' connector type from the top one's name ("DSI-2"; "Virtual-2" on QEMU's virtio GPU)
		std::string type = top.substr(0, top.find('-'));
		err = "no DRM device with two connected " + type + " panels";
		for (auto& path : cards)
		{
			int f = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
			if (f < 0) continue;
			drmModeRes* res = drmModeGetResources(f);
			if (!res) { ::close(f); continue; }
			struct Found { uint32_t conn, crtc; drmModeModeInfo mode; bool top; std::vector<drmModeModeInfo> modes; std::string name; };
			std::vector<Found> found;
			std::vector<uint32_t> used;
			for (int i = 0; i < res->count_connectors && found.size() < 2; i++)
			{
				drmModeConnector* c = drmModeGetConnector(f, res->connectors[i]);
				if (!c) continue;
				const char* tn = drmModeGetConnectorTypeName(c->connector_type);
				if (tn && type == tn && c->connection == DRM_MODE_CONNECTED && c->count_modes > 0)
				{
					// the mode: the kernel command line's (video=<connector>:<mode>) first, then the panel's preferred one
					drmModeModeInfo mode = c->modes[0];
					for (int m = 0; m < c->count_modes; m++)
						if (c->modes[m].type & DRM_MODE_TYPE_PREFERRED) { mode = c->modes[m]; break; }
					for (int m = 0; m < c->count_modes; m++)
						if (c->modes[m].type & DRM_MODE_TYPE_USERDEF) { mode = c->modes[m]; break; }
					std::vector<drmModeModeInfo> modes(c->modes, c->modes + c->count_modes);
					// a CRTC this connector's encoders can drive and the other panel doesn't have
					uint32_t crtc = 0;
					for (int e = 0; e < c->count_encoders && !crtc; e++)
					{
						drmModeEncoder* enc = drmModeGetEncoder(f, c->encoders[e]);
						if (!enc) continue;
						for (int k = 0; k < res->count_crtcs && !crtc; k++)
							if ((enc->possible_crtcs & (1u << k)) && std::find(used.begin(), used.end(), res->crtcs[k]) == used.end())
								crtc = res->crtcs[k];
						drmModeFreeEncoder(enc);
					}
					if (crtc)
					{
						char name[32];
						snprintf(name, sizeof name, "%s-%u", tn, c->connector_type_id);
						used.push_back(crtc);
						found.push_back({ c->connector_id, crtc, mode, top == name, modes, name });
					}
				}
				drmModeFreeConnector(c);
			}
			drmModeFreeResources(res);
			if (found.size() < 2) { ::close(f); continue; }
			// screen 0 is the top panel: the named connector, else the second one
			if (!found[0].top && !found[1].top) std::swap(found[0], found[1]);
			if (found[1].top) std::swap(found[0], found[1]);
			// the panels' preferred modes differ (a display that isn't the RG DS's pair): the bottom one takes the top's
			// size when it has it
			if (found[0].mode.hdisplay != found[1].mode.hdisplay || found[0].mode.vdisplay != found[1].mode.vdisplay)
				for (auto& m : found[1].modes)
					if (m.hdisplay == found[0].mode.hdisplay && m.vdisplay == found[0].mode.vdisplay) { found[1].mode = m; break; }
			if (found[0].mode.hdisplay != found[1].mode.hdisplay || found[0].mode.vdisplay != found[1].mode.vdisplay)
			{
				err = "the two panels have different modes";
				::close(f);
				continue;
			}
			fd = f;
			// the master: the boot's early light-up (--panels-on) may still hold it for a moment; it gives it up as soon
			// as its modesets are queued (a second at most)
			masterAtOpen = handOver;
			for (int t = 0; !handOver && t < 100; t++) { if (drmSetMaster(fd) == 0) { masterAtOpen = true; break; } usleep(10000); }
			W = found[0].mode.hdisplay; H = found[0].mode.vdisplay;
			for (int s = 0; s < 2; s++)
			{
				p[s] = Panel();
				p[s].conn = found[s].conn; p[s].crtc = found[s].crtc;
				p[s].connName = found[s].name;
				memcpy(p[s].mode, &found[s].mode, sizeof p[s].mode);
				if (!makeBuf(p[s].buf[0]) || !makeBuf(p[s].buf[1])) { err = "can't make scanout buffers"; close(); return false; }
			}
			// panels still dark (the boot): both lit at once; else (lit, or the driver won't) as always
			if (!lightBoth() && !handOver) restore();
			return true;
		}
		return false;
	}

	// Both panels lit at the same time. At the boot they are off, and lighting one sleeps ~200 ms in the panel driver
	// (generic_panel_prepare: 20 + 10 + 50 ms, its init sequence, 120 ms); drmModeSetCrtc did one after the other
	// (~0.65 s from banana-ui's start to its first frame on the RG DS, 20 ms on a restart with them lit). One nonblocking
	// atomic modeset per CRTC instead, so the two power-ups overlap (the display controller's own part is under its
	// lock), then the wait for both. false, with nothing changed, when both are lit already or the driver won't
	bool Display::lightBoth()
	{
		bool dark = false;
		for (int s = 0; s < 2; s++)
			if (drmModeCrtc* c = drmModeGetCrtc(fd, p[s].crtc)) { if (!c->mode_valid) dark = true; drmModeFreeCrtc(c); }
		if (!dark || drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1)) return false;
		drmModeAtomicReq* req[2] = {};
		uint32_t blob[2] = {};
		bool ok = true;
		for (int s = 0; s < 2 && ok; s++)
		{
			uint32_t plane = primaryPlane(fd, p[s].crtc);
			uint32_t modeId = propId(fd, p[s].crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID");
			uint32_t active = propId(fd, p[s].crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE");
			uint32_t connCrtc = propId(fd, p[s].conn, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID");
			const char* names[] = { "FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H" };
			const uint64_t values[] = { p[s].buf[p[s].front].fb, p[s].crtc, 0, 0, (uint64_t)W << 16, (uint64_t)H << 16, 0, 0, (uint64_t)W, (uint64_t)H };
			ok = plane && modeId && active && connCrtc && !drmModeCreatePropertyBlob(fd, p[s].mode, sizeof p[s].mode, &blob[s]);
			req[s] = drmModeAtomicAlloc();
			ok = ok && req[s] && drmModeAtomicAddProperty(req[s], p[s].crtc, modeId, blob[s]) >= 0 &&
				drmModeAtomicAddProperty(req[s], p[s].crtc, active, 1) >= 0 && drmModeAtomicAddProperty(req[s], p[s].conn, connCrtc, p[s].crtc) >= 0;
			for (int k = 0; k < 10 && ok; k++)
			{
				uint32_t id = propId(fd, plane, DRM_MODE_OBJECT_PLANE, names[k]);
				ok = id && drmModeAtomicAddProperty(req[s], plane, id, values[k]) >= 0;
			}
		}
		// (the flip events' counter is a member, not a local: one that comes after the second's wait below would
		// otherwise be written into a stack frame that is gone, review 0.4.3)
		int& waiting = lightWaiting;
		waiting = 0;
		int lit = 0;
		const uint32_t commitFlags = DRM_MODE_ATOMIC_ALLOW_MODESET | DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT;
		for (int s = 0; s < 2 && ok; s++)
		{
			// a failed commit (the panel's power-up, its mode, a property) is retried once after a delay, blocking
			// and with ALLOW_MODESET; both the failure and the retry's outcome are logged with the panel's connector
			// and CRTC: a dark panel beside a working one had nothing said about it
			CommitResult r = commitWithRetry(
				[&](uint32_t f) { return drmModeAtomicCommit(fd, req[s], f, &lightWaiting); },
				commitFlags,
				[&](int attempt, uint32_t f, int result, int e)
				{
					const char* what = attempt == 1 ? "atomic commit failed"
						: result == 0 ? "atomic commit retry succeeded" : "atomic commit retry failed";
					if (attempt == 1)
						displayLog("%s (panel %d, connector %s id %u, CRTC %u, flags 0x%x): %s (%d); retrying once "
							"blocking in %d ms%s", what, s, p[s].connName.c_str(), p[s].conn, p[s].crtc, f,
							e ? strerror(e) : "no errno", e, kRetryDelayMs,
							(f & kAtomicAllowModeset) ? " (ALLOW_MODESET already set)" : " with ALLOW_MODESET");
					else if (result == 0)
						displayLog("%s (panel %d, connector %s id %u, CRTC %u, flags 0x%x)",
							what, s, p[s].connName.c_str(), p[s].conn, p[s].crtc, f);
					else
						displayLog("%s (panel %d, connector %s id %u, CRTC %u, flags 0x%x): %s (%d)",
							what, s, p[s].connName.c_str(), p[s].conn, p[s].crtc, f, e ? strerror(e) : "no errno", e);
				});
			if (r.ok) { waiting++; lit++; }
		}
		// --panels-on: the master given up now (the menu can take the display while the panels power up), the wait
		// longer (the RG DS Plus's panels take ~1.2 s): its fd closed on the way, the scanout's black buffers go with it
		// and the panels stay lit for the menu
		if (handOver) drmDropMaster(fd);
		// both done (a flip event each), a second at most (3 for --panels-on)
		for (int t = 0; t < (handOver ? 300 : 100) && waiting > 0; t++)
		{
			pollfd pf = { fd, POLLIN, 0 };
			if (poll(&pf, 1, 10) > 0)
			{
				drmEventContext ev = {};
				ev.version = 2;
				ev.page_flip_handler = flipDone;
				drmHandleEvent(fd, &ev);
			}
		}
		for (int s = 0; s < 2; s++)
		{
			if (req[s]) drmModeAtomicFree(req[s]);
			if (blob[s]) drmModeDestroyPropertyBlob(fd, blob[s]);
		}
		const bool both = lit == 2 && waiting == 0;
		if (!both)
			displayLog("lightBoth: %d of 2 panels' modesets queued, %d flip event%s still pending%s",
				lit, waiting, waiting == 1 ? "" : "s", handOver ? " (handing over)" : "");
		return both;
	}

	// Every plane upright: a plane's rotation outlives the program that set it, and the menu draws with the legacy
	// calls, which never set it. A game that turned the panels' planes (Pocket Native leaves the RG DS Plus's at
	// rotate-180 + reflect-x, its GL picture's way up) had the menu upside down after it. Only planes not upright are
	// touched (a property read each otherwise).
	static void planesUpright(int fd)
	{
		drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
		drmModePlaneRes* pr = drmModeGetPlaneResources(fd);
		for (uint32_t j = 0; pr && j < pr->count_planes; j++)
			if (drmModeObjectProperties* pp = drmModeObjectGetProperties(fd, pr->planes[j], DRM_MODE_OBJECT_PLANE))
			{
				for (uint32_t i = 0; i < pp->count_props; i++)
					if (drmModePropertyRes* p = drmModeGetProperty(fd, pp->props[i]))
					{
						if (!strcmp(p->name, "rotation") && pp->prop_values[i] != DRM_MODE_ROTATE_0 &&
							drmModeObjectSetProperty(fd, pr->planes[j], DRM_MODE_OBJECT_PLANE, p->prop_id, DRM_MODE_ROTATE_0) == 0)
							fprintf(stderr, "banana-ui: display: plane %u was turned (rotation 0x%llx): upright again\n",
								pr->planes[j], (unsigned long long)pp->prop_values[i]);
						drmModeFreeProperty(p);
					}
				drmModeFreeObjectProperties(pp);
			}
		drmModeFreePlaneResources(pr);
	}

	// drmModeSetCrtc with a failure logged: the operation, panel, connector and CRTC. The first three and then every
	// 120th per panel are logged: a flip falling back to SetCrtc every frame with no master would fill the log.
	bool Display::setCrtc(int s, uint32_t fb, const char* op)
	{
		Panel& pn = p[s];
		errno = 0;
		int result = fb ? drmModeSetCrtc(fd, pn.crtc, fb, 0, 0, &pn.conn, 1, (drmModeModeInfo*)pn.mode)
			: drmModeSetCrtc(fd, pn.crtc, 0, 0, 0, nullptr, 0, nullptr);
		if (result == 0) return true;
		const int e = errnoOf(result);
		if (++pn.setFails <= 3 || pn.setFails % 120 == 0)
			displayLog("SetCrtc failed (%s, panel %d, connector %s id %u, CRTC %u, fb %u%s, failure %d): %s (%d)",
				op, s, pn.connName.c_str(), pn.conn, pn.crtc, fb, fb ? "" : ", off", pn.setFails,
				e ? strerror(e) : "no errno", e);
		return false;
	}

	void Display::restore()
	{
		if (fd < 0) return;
		drmSetMaster(fd);
		if (leased < 0) planesUpright(fd);
		for (int s = 0; s < 2; s++)
			if (s != leased) setCrtc(s, p[s].buf[p[s].front].fb, "restore");
		pending = 0;
	}

	// every panel the menu owns to black at once (see kms.h): both buffers zeroed, the first modeset up, and the flip
	// bookkeeping reset so the menu's next present() writes a full frame into the hidden buffer and flips to it
	void Display::blank()
	{
		if (fd < 0) return;
		for (int s = 0; s < 2; s++)
		{
			if (s == leased) continue;
			Panel& pn = p[s];
			for (int b = 0; b < 2; b++)
				if (pn.buf[b].map) memset(pn.buf[b].map, 0, pn.buf[b].size);
			pn.front = 0;
			pn.missed[0] = Damage();
			pn.missed[1] = Damage();
			drmSetMaster(fd);
			setCrtc(s, pn.buf[0].fb, "blank");
		}
		pending = 0;
	}

	// a CRTC's property by name: its id, and its value (0, 0 when there is none)
	static uint32_t crtcProp(int fd, uint32_t crtc, const char* name, uint64_t* value = nullptr)
	{
		uint32_t id = 0;
		drmModeObjectProperties* props = drmModeObjectGetProperties(fd, crtc, DRM_MODE_OBJECT_CRTC);
		for (uint32_t i = 0; props && i < props->count_props && !id; i++)
		{
			drmModePropertyRes* pr = drmModeGetProperty(fd, props->props[i]);
			if (pr && !strcmp(pr->name, name)) { id = pr->prop_id; if (value) *value = props->prop_values[i]; }
			drmModeFreeProperty(pr);
		}
		drmModeFreeObjectProperties(props);
		return id;
	}

	std::string Display::setColors(const ScreenColors& c)
	{
		colors = c;
		return applyColors(leased >= 0 ? leased : 0);
	}

	std::string Display::applyColors(int prefer)
	{
		const ScreenColors& c = colors;
		int target = c.tableScreen(prefer);
		// the other screen corrected, when both are: what the menu draws there, corrected as it is copied out (#74).
		// The buffers drawn before the change are copied again in full on the next frames.
		int soft = target >= 0 && c.corrected(1 - target) ? 1 - target : -1;
		if (soft >= 0) softTable.build(c.cal[soft]);
		if (soft != softScreen || soft >= 0)
			for (auto& pn : p) pn.missed[0] = pn.missed[1] = Damage{ 0, 0, W, H };
		softScreen = soft;
		if (fd < 0) return "no display";
		// the other screen's table off first: the kernel refuses a second one
		for (int s = 0; s < 2; s++)
		{
			if (s == target) continue;
			uint64_t cur = 0;
			uint32_t id = crtcProp(fd, p[s].crtc, "GAMMA_LUT", &cur);
			if (id && cur && drmModeObjectSetProperty(fd, p[s].crtc, DRM_MODE_OBJECT_CRTC, id, 0) != 0)
				return std::string("clearing screen ") + std::to_string(s) + "'s table: " + strerror(errno);
		}
		if (target < 0) return "";
		uint64_t size = 0;
		uint32_t id = crtcProp(fd, p[target].crtc, "GAMMA_LUT", nullptr);
		crtcProp(fd, p[target].crtc, "GAMMA_LUT_SIZE", &size);
		if (!id || size < 2) return "the screen has no colour table";
		std::vector<drm_color_lut> lut(size);
		for (uint64_t i = 0; i < size; i++)
		{
			float in = (float)i / (float)(size - 1);
			lut[i].red = (uint16_t)std::lround(c.cal[target].apply(0, in) * 65535);
			lut[i].green = (uint16_t)std::lround(c.cal[target].apply(1, in) * 65535);
			lut[i].blue = (uint16_t)std::lround(c.cal[target].apply(2, in) * 65535);
			lut[i].reserved = 0;
		}
		// the same table already there: left alone (setting one switches the table off for a frame: a flash on every
		// return from a game)
		{
			uint64_t cur = 0;
			crtcProp(fd, p[target].crtc, "GAMMA_LUT", &cur);
			drmModePropertyBlobRes* b = cur ? drmModeGetPropertyBlob(fd, (uint32_t)cur) : nullptr;
			bool same = b && b->length == lut.size() * sizeof(drm_color_lut) && !memcmp(b->data, lut.data(), b->length);
			drmModeFreePropertyBlob(b);
			if (same) return "";
		}
		uint32_t blob = 0;
		if (drmModeCreatePropertyBlob(fd, lut.data(), lut.size() * sizeof(drm_color_lut), &blob) != 0)
			return std::string("the table: ") + strerror(errno);
		int r = drmModeObjectSetProperty(fd, p[target].crtc, DRM_MODE_OBJECT_CRTC, id, blob);
		int e = errno;
		drmModeDestroyPropertyBlob(fd, blob);	// (the CRTC keeps its own reference)
		return r == 0 ? "" : std::string("setting the table: ") + strerror(e);
	}

	void Display::close()
	{
		if (fd < 0) return;
		for (auto& pn : p) { freeBuf(pn.buf[0]); freeBuf(pn.buf[1]); }
		::close(fd);	// (a lease ends with its lessor's master)
		fd = -1;
		pending = 0;
		leased = -1;
	}

	bool Display::present(const uint32_t* const screens[2], const Damage dmg[2])
	{
		if (fd < 0 || pending) return false;
		bool any = false;
		for (int s = 0; s < 2; s++)
		{
			if (s == leased) continue;	// a game draws there
			Panel& pn = p[s];
			// the hidden buffer missed what changed since it was shown: this frame's part and the last frame's
			int back = pn.front ^ 1;
			Damage d = dmg[s];
			d.add(pn.missed[back]);
			pn.missed[back] = Damage();
			d.x0 = std::max(d.x0, 0); d.y0 = std::max(d.y0, 0);
			d.x1 = std::min(d.x1, W); d.y1 = std::min(d.y1, H);
			if (d.empty()) continue;
			Buf& bf = pn.buf[back];
			// only the columns that changed: the scanout buffer is uncached, every byte written costs
			size_t n = (size_t)(d.x1 - d.x0) * 4;
			if (s == softScreen)
			{
				// (the screen without the colour table, corrected here: a row at a time into cached memory, then copied out
				// as before, the scanout buffer being uncached)
				static thread_local std::vector<uint32_t> row;
				row.resize((size_t)W);
				for (int y = d.y0; y < d.y1; y++)
				{
					softTable.row(row.data(), screens[s] + (size_t)y * W + d.x0, d.x1 - d.x0);
					memcpy(bf.map + (size_t)y * bf.pitch + (size_t)d.x0 * 4, row.data(), n);
				}
			}
			else
				for (int y = d.y0; y < d.y1; y++)
					memcpy(bf.map + (size_t)y * bf.pitch + (size_t)d.x0 * 4, screens[s] + (size_t)y * W + d.x0, n);
			pn.missed[pn.front].add(dmg[s]);	// the buffer going hidden misses this frame (and a repaint asked for: colours)
			if (drmModePageFlip(fd, pn.crtc, bf.fb, DRM_MODE_PAGE_FLIP_EVENT, &pending) == 0)
			{
				pending++;
				pn.front = back;
				any = true;
			}
			else
			{
				// no flip (lost master, a modeset in the way): put the buffer up directly. The master taken again first:
				// opened while the menu before it still played its shutdown animation (a restart), the wait in open()
				// (1 s) ran out, and without the master every flip and every modeset failed: the panels kept the old
				// picture while frames were drawn for nobody (the first-boot arrival "froze", 2026-10-27)
				failedFlips++;
				drmSetMaster(fd);
				if (!setCrtc(s, bf.fb, "flip fallback")) failedSets++;
				pn.front = back;
			}
		}
		return any;
	}

	void Display::handleEvents()
	{
		if (fd < 0) return;
		drmEventContext ev = {};
		ev.version = 2;
		ev.page_flip_handler = flipDone;
		drmHandleEvent(fd, &ev);
	}

	// the display controller's interrupts so far (/proc/interrupts: fe040000.vop, all CPUs), -1 if not found
	static long long vopIrqs()
	{
		FILE* f = fopen("/proc/interrupts", "r");
		if (!f) return -1;
		char line[512];
		long long n = -1;
		while (fgets(line, sizeof line, f))
		{
			if (!strstr(line, "fe040000.vop")) continue;
			char* q = strchr(line, ':');
			if (!q) break;
			n = 0;
			for (q++;;) { char* e; long long v = strtoll(q, &e, 10); if (e == q) break; n += v; q = e; }
			break;
		}
		fclose(f);
		return n;
	}

	long long Display::vopIrqCount() { return vopIrqs(); }

	long Display::stormCheck()
	{
		if (fd < 0 || leased >= 0) return -1;
		long long a = vopIrqs();
		if (a < 0) return -1;
		usleep(200000);
		long long rate = (vopIrqs() - a) * 5;
		static const long MIN = getenv("BANANA_STORM_MIN") ? atol(getenv("BANANA_STORM_MIN")) : 20000;	// (tests: 0 forces it)
		if (rate < MIN) return -1;	// calm: two panels' vblanks and flips are ~120 a second
		for (int s = 0; s < 2; s++) setCrtc(s, 0, "storm check off");
		usleep(50000);
		restore();
		a = vopIrqs();
		usleep(200000);
		long after = (long)((vopIrqs() - a) * 5);
		fprintf(stderr, "banana-ui: display interrupt storm (%lld a second): both panels off and on, %ld a second now\n", rate, after);
		return after;
	}

	int Display::lease(int s)
	{
		if (fd < 0 || s < 0 || s > 1) return -1;
		uint32_t plane = primaryPlane(fd, p[s].crtc);
		if (!plane) return -1;
		// both screens corrected: the colour table to the game's screen before it is leased (the game draws there
		// itself; the menu's panel beside it is corrected in present()) (#74)
		const bool moved = colors.tableScreen(s) != colors.tableScreen(0);
		if (moved)
		{
			std::string e = applyColors(s);
			if (!e.empty()) displayLog("screen colours for the game's screen: %s", e.c_str());
		}
		// (and an overlay plane when there is a free one: BananaFront's pop-ups over the game; RetroArch ignores it)
		const uint32_t over = overlayPlane(fd, p[s].crtc);
		uint32_t objs[4] = { p[s].conn, p[s].crtc, plane, over }, lessee = 0;
		int l = drmModeCreateLease(fd, objs, over ? 4 : 3, 0, &lessee);	// (no CLOEXEC: the game's process inherits it)
		if (l < 0 && over) l = drmModeCreateLease(fd, objs, 3, 0, &lessee);
		if (l >= 0) leased = s;
		else if (moved) applyColors(0);	// (no game there after all: the table back where the menu has it)
		return l;
	}
}
