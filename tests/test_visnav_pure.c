/* Bolt PCHIE (C port) - visnav_pure_test.cpp (7227c05). Compiles the VISNAV_PURE regions (no model, no game).
 * MIT License, (c) 2026 Jaydee Wetwork / Wet Wafer Works. */
#include "pchie_c/common.h"
#include "pchie_c/visnav.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define kFloor PCHIE_VISNAV_FLOOR
#define kWall PCHIE_VISNAV_WALL
#define kPit PCHIE_VISNAV_PIT
#define kKey PCHIE_VISNAV_KEY
#define kDoor PCHIE_VISNAV_DOOR
#define kExit PCHIE_VISNAV_EXIT
#define kUnknown PCHIE_VISNAV_UNKNOWN
#define kFwd PCHIE_VISNAV_FWD
#define kRight PCHIE_VISNAV_RIGHT
#define kBack PCHIE_VISNAV_BACK
#define kLeft PCHIE_VISNAV_LEFT
#define kTake PCHIE_VISNAV_TAKE
#define kOpen PCHIE_VISNAV_OPEN
#define kNAct PCHIE_VISNAV_N_ACT
#define kActWord pchie_visnav_act_word
#define kSeenWord pchie_visnav_seen_word
typedef pchie_visnav_dir_view DirView;
typedef pchie_visnav_in DecideIn;
typedef pchie_visnav_out DecideOut;
typedef pchie_visnav_enc EncCfg;
typedef pchie_visnav_shut ShutMemory;
#define build_obs pchie_visnav_build_obs
#define gate pchie_visnav_gate
#define first_occluder pchie_visnav_first_occluder
#define occluder_world pchie_visnav_occluder_world
#define key_bands_clean pchie_visnav_key_bands_clean
#define reach_fields pchie_visnav_reach_fields

static int fails = 0, passes = 0;
#define CHECK(c, msg)                                                                                                  \
	do                                                                                                                 \
	{                                                                                                                  \
		if(c)                                                                                                          \
		{                                                                                                              \
			++passes;                                                                                                  \
			printf("  PASS %s\n", msg);                                                                                \
		}                                                                                                              \
		else                                                                                                           \
		{                                                                                                              \
			++fails;                                                                                                   \
			printf("  FAIL %s\n", msg);                                                                                \
		}                                                                                                              \
	} while(0)

static void allowed_str(const DecideOut *o, char *s, size_t cap)
{
	s[0] = 0;
	for(int k = 0; k < kNAct; ++k)
	{
		if(!o->allowed[k]) continue;
		if(s[0]) strncat(s, ",", cap - strlen(s) - 1);
		strncat(s, kActWord[k], cap - strlen(s) - 1);
	}
}
static void view_of(const char *phrase, DirView *v)
{
	pchie_visnav_dir_view_init(v);
	const char *p = phrase;
	while(v->n < 4 && *p)
	{
		while(*p == ' ')
			++p;
		if(!*p) break;
		const char *comma = strchr(p, ',');
		size_t n = comma ? (size_t)(comma - p) : strlen(p);
		while(n && p[n - 1] == ' ')
			--n;
		char w[32];
		if(n >= sizeof w) n = sizeof w - 1;
		memcpy(w, p, n);
		w[n] = 0;
		if(strcmp(w, "more") == 0)
		{
			v->open_beyond = true;
			break;
		}
		int k = kUnknown;
		for(int j = 0; j < 8; ++j)
			if(strcmp(w, kSeenWord[j]) == 0) k = j;
		v->cells[v->n++] = k;
		if(!comma) break;
		p = comma + 1;
	}
}
static void mk(DecideIn *in,
			   const char *f,
			   const char *r,
			   const char *b,
			   const char *l,
			   int carry,
			   int sf,
			   int sr,
			   int sb,
			   int sl,
			   int nf,
			   int nr,
			   int nb,
			   int nl)
{
	pchie_visnav_in_init(in);
	const char *ph[4] = {f, r, b, l};
	int sh[4] = {sf, sr, sb, sl};
	int nv[4] = {nf, nr, nb, nl};
	for(int k = 0; k < 4; ++k)
	{
		DirView v;
		view_of(ph[k], &v);
		pchie_visnav_dir_phrase(&v, in->phrase[k], sizeof in->phrase[k]);
		in->cell1[k] = v.cells[0];
		first_occluder(&v, &in->occ[k], &in->occ_at[k]);
		in->shut[k] = sh[k] != 0;
		in->nvis[k] = nv[k];
	}
	in->carrying = carry != 0;
	snprintf(in->recent, sizeof in->recent, "none");
}
/* mk defaults: sf=sr=sb=sl=false, nf=0,nr=0,nb=1,nl=1 — call via mkd / mks */
static void mkd(DecideIn *in, const char *f, const char *r, const char *b, const char *l, int carry)
{
	mk(in, f, r, b, l, carry, 0, 0, 0, 0, 0, 0, 1, 1);
}
static void mks(DecideIn *in, const char *f, const char *r, const char *b, const char *l, int carry, int sf)
{
	mk(in, f, r, b, l, carry, sf, 0, 0, 0, 0, 0, 1, 1);
}
static void show(const char *name, DecideIn *in, DecideOut *o)
{
	pchie_visnav_out_init(o);
	build_obs(in, o);
	gate(in, o);
	char al[128];
	allowed_str(o, al, sizeof al);
	printf("[%s] allowed={%s} open_r=%d take_r=%d\n%s\n", name, al, o->open_r, o->take_r, o->obs);
}
static void mkr(DecideIn *in, const char *f, int carry, int reach, int shut)
{
	mks(in, f, "wall", "floor, floor, more", "wall", carry, shut);
	for(int r = 0; r < 4; ++r)
		in->occ_world[r] = in->occ_at[r];
	in->reach = reach;
}

static int run_unit(void)
{
	printf("== gate / loop-breaker unit tests (pure regions of the scratch source) ==\n");
	DecideOut o;
	{
		DecideIn in;
		mkd(&in, "floor, door", "wall", "floor, floor, more", "floor, wall", 1);
		show("T1 d031 first look, not shut", &in, &o);
		CHECK(o.allowed[kFwd] && o.allowed[kBack] && o.allowed[kLeft] && !o.allowed[kRight],
			  "T1 forward/back/left are walk leaves, right (wall) is not");
		CHECK(!o.allowed[kOpen], "T1 open is NOT a leaf before any failed walk (door in cell 2 is not promoted)");
		CHECK(strstr(o.obs, "forward: floor, door (new)") != NULL, "T1 forward still tagged (new) before a failure");
	}
	{
		DecideIn in;
		mks(&in, "floor, door", "wall", "floor, floor, more", "floor, wall", 1, 1);
		show("T2 after one timeout, shut", &in, &o);
		CHECK(!o.allowed[kFwd], "T2 shut forward is dropped from allowed");
		CHECK(strstr(o.obs, "forward: floor, door (shut)") != NULL &&
				  strstr(o.obs, "forward: floor, door (new)") == NULL,
			  "T2 shut forward tagged (shut), not (new)");
		CHECK(strstr(o.blank, "forward: unknown (shut)") != NULL, "T2 blank control also says (shut)");
		CHECK(o.allowed[kOpen] && o.open_r == kFwd,
			  "T2 open is a leaf on forward (carrying, first non-floor occluder = door in cell 2)");
		CHECK(o.allowed[kBack] && o.allowed[kLeft], "T2 back and left remain leaves");
		CHECK(o.n_allowed == 3, "T2 leaves are exactly back, left, open");
	}
	{
		DecideIn in;
		mks(&in, "floor, door", "wall", "floor, floor, more", "floor, wall", 0, 1);
		show("T3 shut, not carrying", &in, &o);
		CHECK(!o.allowed[kOpen] && !o.allowed[kFwd] && o.allowed[kBack] && o.allowed[kLeft],
			  "T3 no open without the key; forward dropped");
	}
	{
		DecideIn in;
		mks(&in, "floor, key", "wall", "floor, floor, more", "floor, wall", 1, 1);
		show("T4 old phrase floor,key shut", &in, &o);
		CHECK(!o.allowed[kFwd] && !o.allowed[kOpen] && o.allowed[kBack] && o.allowed[kLeft],
			  "T4 loop-breaker alone drops forward; open needs the door label");
	}
	{
		DecideIn in;
		mks(&in, "floor, floor, door", "wall", "floor, more", "wall", 1, 1);
		show("T5 door in cell 3 shut", &in, &o);
		CHECK(!o.allowed[kOpen], "T5 door in cell 3 never makes open a leaf, even shut");
	}
	{
		DecideIn in;
		mkd(&in, "floor, floor, door", "wall", "floor, more", "wall", 1);
		show("T6 d029 not shut", &in, &o);
		CHECK(o.allowed[kFwd] && !o.allowed[kOpen], "T6 d029 forward walk, no open (as in the run)");
	}
	{
		DecideIn in;
		mkd(&in, "door", "wall", "floor, more", "wall", 1);
		show("T7 adjacent door cell1", &in, &o);
		CHECK(o.allowed[kOpen] && o.open_r == kFwd && !o.allowed[kFwd],
			  "T7 door in cell 1 + key -> open leaf (unchanged)");
	}
	{
		DecideIn in;
		mkd(&in, "key", "wall", "floor, floor, more", "floor, wall", 0);
		show("T8 d025 key", &in, &o);
		CHECK(o.allowed[kTake] && o.take_r == kFwd && !o.allowed[kOpen], "T8 real key -> take leaf (unchanged)");
		in.shut[kFwd] = true;
		build_obs(&in, &o);
		gate(&in, &o);
		CHECK(o.allowed[kTake], "T8b take survives a shut flag");
	}
	{
		DecideIn in;
		mk(&in, "floor, more", "floor, more", "floor, more", "floor, more", 0, 1, 1, 1, 0, 0, 0, 1, 1);
		show("T9 three shut", &in, &o);
		CHECK(o.allowed[kLeft] && !o.allowed[kFwd] && !o.allowed[kRight] && !o.allowed[kBack],
			  "T9 only the unshut way is a leaf");
		in.shut[kLeft] = true;
		build_obs(&in, &o);
		gate(&in, &o);
		CHECK(o.n_allowed == 4, "T9b all four shut -> last-resort fallback (all walks)");
	}
	{
		int bad = 0;
		for(int c = 0; c < 8; ++c)
			for(int carry = 0; carry < 2; ++carry)
			{
				DecideIn in;
				pchie_visnav_in_init(&in);
				for(int r = 0; r < 4; ++r)
				{
					in.cell1[r] = (c + r) % 8;
					in.occ[r] = in.cell1[r] == kFloor ? kDoor : in.cell1[r];
					in.occ_at[r] = 2;
				}
				in.carrying = carry;
				DecideOut n;
				pchie_visnav_out_init(&n);
				gate(&in, &n);
				bool al[kNAct] = {0};
				int tr = -1, orr = -1;
				for(int r = 0; r < 4; ++r)
				{
					const int c1 = in.cell1[r];
					if(c1 == kFloor || c1 == kExit) al[r] = true;
					if(c1 == kKey && carry) al[r] = true;
					if(c1 == kKey && !carry && tr < 0) tr = r;
					if(c1 == kDoor && carry && orr < 0) orr = r;
				}
				if(tr >= 0) al[kTake] = true;
				if(orr >= 0) al[kOpen] = true;
				int na = 0;
				for(int k = 0; k < kNAct; ++k)
					na += al[k];
				if(!na)
					for(int k = 0; k < 4; ++k)
						al[k] = true;
				for(int k = 0; k < kNAct; ++k)
					if(al[k] != n.allowed[k]) ++bad;
				if(tr != n.take_r || orr != n.open_r) ++bad;
			}
		CHECK(bad == 0,
			  "T10 with no shut direction the gate equals the pre-fix rule (16 combos, incl. floor-then-door views)");
	}
	{
		ShutMemory m;
		pchie_visnav_shut_init(&m);
		CHECK(!pchie_visnav_shut_is(&m, 11, 13, 3), "T11 edge (11,13)->W not shut before d031");
		pchie_visnav_shut_mark(&m, 11, 13, 3);
		CHECK(pchie_visnav_shut_is(&m, 11, 13, 3), "T11 one timed-out walk marks (11,13)->W shut");
		CHECK(!pchie_visnav_shut_is(&m, 11, 13, 1) && !pchie_visnav_shut_is(&m, 12, 13, 3),
			  "T11 other edges unaffected");
		pchie_visnav_shut_clear(&m, 11, 13, 3);
		CHECK(!pchie_visnav_shut_is(&m, 11, 13, 3),
			  "T11 successful open clears the edge so the door cell can be walked");
	}
	{
		ShutMemory m;
		pchie_visnav_shut_init(&m);
		int x = 11, y = 13, heading = 3, carry = 1, bumps = 0;
		char trace[256] = {0};
		for(int dec = 31; dec < 36; ++dec)
		{
			DecideIn in;
			mks(&in, "floor, door", "wall", "floor, floor, more", "floor, wall", carry,
				pchie_visnav_shut_is(&m, x, y, heading));
			DecideOut q;
			pchie_visnav_out_init(&q);
			build_obs(&in, &q);
			gate(&in, &q);
			int ch = q.allowed[kFwd] ? kFwd : (q.allowed[kOpen] ? kOpen : -1);
			if(ch < 0)
				for(int k = 0; k < kNAct; ++k)
					if(q.allowed[k])
					{
						ch = k;
						break;
					}
			char bit[32];
			snprintf(bit, sizeof bit, "d%d:%s ", dec, kActWord[ch]);
			strncat(trace, bit, sizeof trace - strlen(trace) - 1);
			if(ch == kFwd)
			{
				++bumps;
				pchie_visnav_shut_mark(&m, x, y, heading);
				continue;
			}
			if(ch == kOpen)
			{
				pchie_visnav_shut_clear(&m, x, y, heading);
				break;
			}
			break;
		}
		printf("[T12] replay: %s bumps=%d\n", trace, bumps);
		CHECK(bumps == 1, "T12 exactly one blocked walk before the forward leaf is gone (was 53)");
		CHECK(strstr(trace, "d32:open") != NULL,
			  "T12 with the fixed phrase and key, open is reachable at d032 (if the model picks it)");
	}

	printf("== --reach tests ==\n");
	for(int k = 1; k <= 3; ++k)
	{
		char ph[64] = {0};
		for(int j = 1; j < k; ++j)
			strncat(ph, "floor, ", sizeof ph - strlen(ph) - 1);
		strncat(ph, "key", sizeof ph - strlen(ph) - 1);
		DecideIn in;
		mkr(&in, ph, 0, 4, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		char m[128];
		snprintf(m, sizeof m, "R1 key %d block(s) ahead + reach 4 -> take leaf, take_w=%d", k, k);
		CHECK(q.allowed[kTake] && q.take_r == kFwd && q.take_w == k, m);
	}
	{
		DecideIn in;
		mkr(&in, "floor, floor, floor, key", 0, 4, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(q.allowed[kTake] && q.take_w == 4, "R1b key 4 blocks ahead -> take leaf at 4 (no walk onto it)");
		CHECK(q.allowed[kFwd], "R1b forward walk stays a leaf too (the model chooses)");
	}
	for(int k = 1; k <= 4; ++k)
	{
		char ph[64] = {0};
		for(int j = 1; j < k; ++j)
			strncat(ph, "floor, ", sizeof ph - strlen(ph) - 1);
		strncat(ph, "door", sizeof ph - strlen(ph) - 1);
		DecideIn in;
		mkr(&in, ph, 1, 4, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		char m[128];
		snprintf(m, sizeof m, "R2 door %d block(s) ahead + key + reach 4 -> open leaf, open_w=%d, not shut", k, k);
		CHECK(q.allowed[kOpen] && q.open_r == kFwd && q.open_w == k && !in.shut[kFwd], m);
	}
	for(int w = 5; w <= 8; ++w)
	{
		DecideIn in;
		mkr(&in, "floor, floor, floor, door", 1, 4, 0);
		in.occ_world[kFwd] = w;
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		DecideIn ik;
		mkr(&ik, "floor, floor, key", 0, 4, 0);
		ik.occ_world[kFwd] = w;
		DecideOut qk;
		pchie_visnav_out_init(&qk);
		build_obs(&ik, &qk);
		gate(&ik, &qk);
		char m[128];
		snprintf(m, sizeof m, "R3 door/key %d blocks ahead -> neither open nor take is a leaf", w);
		CHECK(!q.allowed[kOpen] && !qk.allowed[kTake], m);
	}
	{
		DecideIn in;
		mkr(&in, "floor, floor, door", 1, 2, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(!q.allowed[kOpen], "R3b reach 2: a door 3 blocks ahead is not a leaf");
	}
	{
		DecideIn a1;
		mkr(&a1, "floor, key", 1, 4, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&a1, &q);
		gate(&a1, &q);
		CHECK(!q.allowed[kTake] && !q.allowed[kOpen], "R4 carrying + key ahead -> no take, no open");
		DecideIn a2;
		mkr(&a2, "floor, door", 0, 4, 0);
		build_obs(&a2, &q);
		gate(&a2, &q);
		CHECK(!q.allowed[kOpen] && !q.allowed[kTake], "R4 not carrying + door ahead -> no open, no take");
		DecideIn a3;
		mkr(&a3, "floor, floor, exit", 1, 4, 0);
		build_obs(&a3, &q);
		gate(&a3, &q);
		CHECK(!q.allowed[kOpen] && !q.allowed[kTake], "R4 exit ahead is never take/open");
		DecideIn a4;
		mkr(&a4, "floor, wall", 1, 4, 0);
		build_obs(&a4, &q);
		gate(&a4, &q);
		CHECK(!q.allowed[kOpen] && !q.allowed[kTake], "R4 wall ahead is never take/open");
	}
	{
		DecideIn in;
		mkr(&in, "floor, pit", 1, 4, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(!q.allowed[kOpen], "R5 pit before anything -> no open");
	}
	{
		DecideIn in;
		mkr(&in, "key", 0, 4, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(q.allowed[kTake] && q.take_w == 1, "R6 adjacent key -> take, take_w=1");
		DecideIn i2;
		mkr(&i2, "door", 1, 4, 0);
		build_obs(&i2, &q);
		gate(&i2, &q);
		CHECK(q.allowed[kOpen] && q.open_w == 1 && !q.allowed[kFwd],
			  "R6 adjacent door -> open, open_w=1, no forward walk");
	}
	{
		int bad = 0;
		const char *phs[] = {"key",
							 "floor, key",
							 "floor, floor, key",
							 "door",
							 "floor, door",
							 "floor, floor, door",
							 "floor, floor, floor, door",
							 "floor, more",
							 "wall",
							 "floor, exit",
							 "pit"};
		for(int pi = 0; pi < 11; ++pi)
			for(int carry = 0; carry < 2; ++carry)
				for(int sh = 0; sh < 2; ++sh)
				{
					DecideIn in;
					mkr(&in, phs[pi], carry, 0, sh);
					DecideOut q;
					pchie_visnav_out_init(&q);
					build_obs(&in, &q);
					gate(&in, &q);
					DecideIn ref;
					mks(&ref, phs[pi], "wall", "floor, floor, more", "wall", carry, sh);
					DecideOut qr;
					pchie_visnav_out_init(&qr);
					build_obs(&ref, &qr);
					gate(&ref, &qr);
					for(int k = 0; k < kNAct; ++k)
						if(q.allowed[k] != qr.allowed[k]) ++bad;
					if(q.take_r != qr.take_r || q.open_r != qr.open_r || strcmp(q.obs, qr.obs) != 0 ||
					   strcmp(q.blank, qr.blank) != 0)
						++bad;
					if((q.take_r >= 0 && q.take_w != 1) || (q.open_r >= 0 && q.open_w != 1)) ++bad;
				}
		CHECK(bad == 0,
			  "R7 --reach 0 gate/obs identical to the way-shut gate (44 combos); every flag-off target is 1 block");
	}
	{
		DecideIn in;
		mkr(&in, "floor, door", 1, 4, 1);
		in.occ_world[kFwd] = 2;
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(!q.allowed[kFwd], "R8 shut forward still dropped from the walk leaves with reach 4");
		CHECK(q.allowed[kOpen] && q.open_w == 1,
			  "R8 shut + door band 2 -> open at 1 block (odometry: the walk into block 1 was blocked)");
		DecideIn s3;
		mkr(&s3, "floor, floor, door", 1, 4, 1);
		build_obs(&s3, &q);
		gate(&s3, &q);
		CHECK(!q.allowed[kOpen] && !q.allowed[kFwd],
			  "R8b shut + door read 3 blocks ahead -> no ranged open (bump contradicts clear floor), no walk");
	}
	{
		DirView v;
		view_of("floor, door", &v);
		v.bpct[0][0] = 60;
		v.bpct[0][3] = 18;
		v.bpct[0][4] = 20;
		int kind, at;
		first_occluder(&v, &kind, &at);
		CHECK(occluder_world(&v, kind, at) == 1, "R9 glass-at-feet signature maps band-2 door to 1 block");
		DirView p;
		view_of("floor, door", &p);
		p.bpct[0][0] = 92;
		p.bpct[0][4] = 3;
		first_occluder(&p, &kind, &at);
		CHECK(occluder_world(&p, kind, at) == 2, "R9 probe door two cells away (clean floor band 1) stays 2 blocks");
		DecideIn in;
		mkd(&in, "floor, door", "wall", "floor, floor, more", "floor, wall", 1);
		in.reach = 4;
		reach_fields(&v, &in, kFwd);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(q.allowed[kOpen] && q.open_w == 1 && !in.shut[kFwd],
			  "R9 d031 first look + key + reach 4 -> open leaf at 1 block, no bump first");
	}
	{
		DirView v;
		view_of("floor, floor, key", &v);
		v.bpct[2][3] = 48;
		v.bpct[2][4] = 44;
		v.bpct[3][3] = 29;
		v.bpct[3][4] = 27;
		DecideIn in;
		mkd(&in, "floor, floor, key", "wall", "floor, more", "wall", 0);
		in.reach = 4;
		int kind, at;
		first_occluder(&v, &kind, &at);
		in.occ[0] = kind;
		in.occ_at[0] = at;
		reach_fields(&v, &in, kFwd);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(!q.allowed[kTake], "R10 glassy key bands (d030) -> no ranged take");
		DirView kv;
		view_of("key", &kv);
		kv.bpct[0][3] = 44;
		kv.bpct[1][3] = 98;
		first_occluder(&kv, &kind, &at);
		CHECK(key_bands_clean(&kv, at), "R10 d025 real key bands are clean");
	}
	{
		DecideIn in;
		mkr(&in, "floor, floor, door", 1, 4, 0);
		in.reach_miss[kFwd] = true;
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(!q.allowed[kOpen] && q.allowed[kFwd], "R11 reach_miss -> ranged open dropped, forward walk kept");
		DecideIn i2;
		mkr(&i2, "door", 1, 4, 0);
		i2.reach_miss[kFwd] = true;
		build_obs(&i2, &q);
		gate(&i2, &q);
		CHECK(q.allowed[kOpen] && q.open_w == 1, "R11b reach_miss never removes the flush (old-rule) open");
	}
	{
		DecideIn in;
		mkd(&in, "floor, floor, floor, more", "wall", "floor, more", "floor, floor, floor, door", 1);
		in.reach = 4;
		for(int r = 0; r < 4; ++r)
			in.occ_world[r] = in.occ_at[r];
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(q.allowed[kOpen] && q.open_r == kLeft && q.open_w == 4,
			  "R12 d028: door 4 blocks to the left -> open leaf (left) at 4");
		DecideIn i2;
		mkd(&i2, "floor, floor, door", "wall", "floor, more", "wall", 1);
		i2.reach = 4;
		for(int r = 0; r < 4; ++r)
			i2.occ_world[r] = i2.occ_at[r];
		build_obs(&i2, &q);
		gate(&i2, &q);
		CHECK(q.allowed[kOpen] && q.open_w == 3 && q.allowed[kFwd],
			  "R12 d029: door 3 ahead -> open leaf at 3 and the forward walk");
	}
	{
		DecideIn in;
		mkr(&in, "floor, floor, door", 1, 4, 0);
		DecideOut q;
		pchie_visnav_out_init(&q);
		build_obs(&in, &q);
		gate(&in, &q);
		CHECK(strstr(q.obs, "forward: floor, floor, door (new; the door is within reach)") != NULL,
			  "R13 ranged door tagged in the live view");
		CHECK(strstr(q.blank, "within reach") == NULL, "R13 blank control carries no reach tag");
		DecideIn k;
		mkr(&k, "floor, key", 0, 4, 0);
		build_obs(&k, &q);
		CHECK(strstr(q.obs, "forward: floor, key (new; the key is within reach)") != NULL, "R13 ranged key tagged");
		DecideIn f;
		mkr(&f, "door", 1, 4, 0);
		build_obs(&f, &q);
		CHECK(strstr(q.obs, "forward: door\n") != NULL, "R13 flush door view text unchanged (no tag)");
		DecideIn n;
		mkr(&n, "floor, floor, door", 0, 4, 0);
		build_obs(&n, &q);
		CHECK(strstr(q.obs, "within reach") == NULL, "R13 no key carried -> no door tag");
	}
	printf("== %d passed, %d failed ==\n", passes, fails);
	return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
	pchie_utf8_args(&argc, &argv);
	if(argc >= 3 && strcmp(argv[1], "--encode") == 0)
	{
		EncCfg c;
		pchie_visnav_enc_defaults(&c);
		char err[256];
		if(!pchie_visnav_enc_load(&c, argv[2], err, sizeof err))
		{
			printf("cfg: %s\n", err);
			return 1;
		}
		for(int i = 3; i < argc; ++i)
		{
			FILE *f = fopen(argv[i], "rb");
			if(!f)
			{
				printf("%s\tERR cannot open\n", argv[i]);
				continue;
			}
			if(fseek(f, 0, SEEK_END) != 0)
			{
				fclose(f);
				continue;
			}
			long sz = ftell(f);
			rewind(f);
			uint8_t *png = malloc((size_t)sz);
			size_t got = png ? fread(png, 1, (size_t)sz, f) : 0;
			fclose(f);
			if(!png || got != (size_t)sz)
			{
				free(png);
				printf("%s\tERR read\n", argv[i]);
				continue;
			}
			uint8_t *rgb = NULL;
			size_t rn = 0;
			int w = 0, h = 0;
			if(!pchie_visnav_png_decode(png, (size_t)sz, &w, &h, &rgb, &rn, err, sizeof err))
			{
				printf("%s\tERR %s\n", argv[i], err);
				free(png);
				continue;
			}
			DirView v;
			pchie_visnav_encode_dir(&c, w, h, rgb, &v);
			char ph[PCHIE_VISNAV_PHRASE];
			pchie_visnav_dir_phrase(&v, ph, sizeof ph);
			printf("%s\t%s\t%s\n", argv[i], ph, v.band_pct);
			free(png);
			free(rgb);
		}
		return 0;
	}
	return run_unit();
}
