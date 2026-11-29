    /* ---- Watcher: duplicate, out-of-range and over-long input (untrusted stream files). ---- */
    {
        pchie_tesla_watcher w;
        const char *err = "";
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, lim, &err);
        size_t disc_i = 0;
        for (size_t i = 0; i < honest40.n_steps; ++i) {
            pchie_tesla_watcher_accept_step(&w, &honest40.steps[i]);
            if (i == 3) pchie_tesla_watcher_accept_step(&w, &honest40.steps[3]);
            while (disc_i < honest40.n_on && honest40.disclose_after_step[disc_i] == i)
                pchie_tesla_watcher_accept_disclosure(&w, &honest40.on_schedule[disc_i++]);
        }
        pchie_tesla_watcher_note_end_of_steps(&w);
        for (size_t i = 0; i < honest40.n_trail; ++i) pchie_tesla_watcher_accept_disclosure(&w, &honest40.trailing[i]);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        bool unique = true;
        for (size_t i = 0; i < r.n_released; ++i)
            for (size_t j = i + 1; j < r.n_released; ++j)
                if (r.released[i].step_index == r.released[j].step_index) unique = false;
        check(has_flag(&r, PCHIE_TESLA_DUPLICATE) && !r.all_verified && unique && r.failed_at == 3,
              "watcher: a duplicated step index is flagged, all_verified is false, nothing is released twice");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        pchie_tesla_watcher w;
        const char *err = "";
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, lim, &err);
        pchie_tesla_step dup = honest40.steps[10];
        if (dup.payload_len) dup.payload_hash[0] ^= 1;
        for (size_t i = 0; i < honest40.n_steps; ++i) {
            pchie_tesla_watcher_accept_step(&w, &honest40.steps[i]);
            if (i == 11) pchie_tesla_watcher_accept_step(&w, &dup);
        }
        pchie_tesla_watcher_note_end_of_steps(&w);
        for (size_t i = 0; i < honest40.n_on; ++i) pchie_tesla_watcher_accept_disclosure(&w, &honest40.on_schedule[i]);
        for (size_t i = 0; i < honest40.n_trail; ++i) pchie_tesla_watcher_accept_disclosure(&w, &honest40.trailing[i]);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(has_flag(&r, PCHIE_TESLA_DUPLICATE) && !r.all_verified && r.failed_at <= 10,
              "watcher: a second, altered packet for an index already seen is rejected from that index on");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        pchie_tesla_watcher w;
        const char *err = "";
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, lim, &err);
        for (size_t i = 0; i < 5; ++i) pchie_tesla_watcher_accept_step(&w, &honest40.steps[i]);
        pchie_tesla_step big = honest40.steps[0];
        big.step_index = (1ull << 40);
        big.interval_index = (uint32_t)(big.step_index / honest40.sch.I);
        pchie_tesla_watcher_accept_step(&w, &big);
        pchie_tesla_watcher_accept_step(&w, &honest40.steps[5]);
        pchie_tesla_watcher_note_end_of_steps(&w);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(has_flag(&r, PCHIE_TESLA_OUT_OF_RANGE) && !r.all_verified && r.n_gaps <= 5,
              "watcher: a step index past the limit stops the stream with out-of-range (bounded work)");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        pchie_tesla_watcher w;
        const char *err = "";
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, lim, &err);
        pchie_tesla_disclosure forged;
        memset(&forged, 0, sizeof forged);
        forged.interval_index = 0xFFFFFFFFu;
        memcpy(forged.key, honest40.commitment, 32);
        pchie_tesla_watcher_accept_disclosure(&w, &forged);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(has_flag(&r, PCHIE_TESLA_OUT_OF_RANGE) && !has_flag(&r, PCHIE_TESLA_EARLY_DISCLOSURE) && !r.all_verified,
              "watcher: a disclosure at interval 2^32-1 is refused before any hashing (no wrap-around forgery)");
        check(!pchie_tesla_key_belongs(honest40.commitment, 32, 0, honest40.commitment, 32),
              "key chain: the public commitment is never accepted as interval key 0");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        lim.max_intervals = 16;
        lim.max_packets = 50;
        pchie_tesla_watcher w;
        const char *err = "";
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, lim, &err);
        for (int i = 0; i < 1000; ++i) pchie_tesla_watcher_accept_disclosure(&w, &honest40.on_schedule[0]);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        const size_t n_flags = r.n_flags;
        check(has_flag(&r, PCHIE_TESLA_TOO_LONG) && !r.all_verified && n_flags < 100,
              "watcher: more packets than the limit stops the stream with too-long (bounded report)");
        pchie_tesla_watch_limits tight = pchie_tesla_watch_limits_default();
        tight.max_intervals = 2;
        pchie_tesla_watcher w2;
        (void)pchie_tesla_watcher_init(&w2, honest40.commitment, 32, honest40.sch, tight, &err);
        for (size_t i = 0; i < honest40.n_steps; ++i) pchie_tesla_watcher_accept_step(&w2, &honest40.steps[i]);
        pchie_tesla_watch_result r2;
        pchie_tesla_watch_result_init(&r2);
        (void)pchie_tesla_watcher_finish(&w2, &r2);
        check(has_flag(&r2, PCHIE_TESLA_OUT_OF_RANGE) && !r2.all_verified,
              "watcher: steps past max_intervals * I are out of range");
        pchie_tesla_schedule bad = pchie_tesla_schedule_default();
        bad.I = PCHIE_TESLA_MAX_I + 1;
        pchie_tesla_watcher w3;
        const bool ok3 = pchie_tesla_watcher_init(&w3, honest40.commitment, 32, bad, pchie_tesla_watch_limits_default(), &err);
        check(!ok3, "watcher: a schedule with an oversized interval length is refused");
        if (ok3) pchie_tesla_watcher_free(&w3);
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watch_result_free(&r2);
        pchie_tesla_watcher_free(&w);
        pchie_tesla_watcher_free(&w2);
    }
    {
        pchie_tesla_watcher w;
        const char *err = "";
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, lim, &err);
        for (size_t i = 0; i < 8; ++i) pchie_tesla_watcher_accept_step(&w, &honest40.steps[i]);
        pchie_tesla_watcher_note_end_of_steps(&w);
        pchie_tesla_disclosure k0;
        memset(&k0, 0, sizeof k0);
        k0.interval_index = 0;
        memcpy(k0.key, honest40.on_schedule[0].key, 32);
        pchie_tesla_watcher_accept_disclosure(&w, &k0);
        for (size_t i = 8; i < 16; ++i) pchie_tesla_watcher_accept_step(&w, &honest40.steps[i]);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(honest40.on_schedule[0].interval_index == 0 && has_flag(&r, PCHIE_TESLA_AFTER_END) && !r.all_verified,
              "watcher: a step after end-steps fails the stream (no early key passes as verified)");
        pchie_tesla_watcher w2;
        (void)pchie_tesla_watcher_init(&w2, honest40.commitment, 32, honest40.sch, lim, &err);
        for (size_t i = 0; i < honest40.n_steps; ++i) pchie_tesla_watcher_accept_step(&w2, &honest40.steps[i]);
        pchie_tesla_watcher_note_end_of_steps(&w2);
        pchie_tesla_watcher_note_end_of_steps(&w2);
        for (size_t i = 0; i < honest40.n_on; ++i) pchie_tesla_watcher_accept_disclosure(&w2, &honest40.on_schedule[i]);
        for (size_t i = 0; i < honest40.n_trail; ++i) pchie_tesla_watcher_accept_disclosure(&w2, &honest40.trailing[i]);
        pchie_tesla_watch_result r2;
        pchie_tesla_watch_result_init(&r2);
        (void)pchie_tesla_watcher_finish(&w2, &r2);
        check(has_flag(&r2, PCHIE_TESLA_AFTER_END) && !r2.all_verified, "watcher: a second end-steps is flagged and fails the stream");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watch_result_free(&r2);
        pchie_tesla_watcher_free(&w);
        pchie_tesla_watcher_free(&w2);
    }
    {
        pchie_tesla_schedule big_i = {PCHIE_TESLA_MAX_I, 2};
        const uint64_t n = PCHIE_TESLA_MAX_STEPS - 1;
        pchie_tesla_watcher w;
        const char *err = "";
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, big_i, pchie_tesla_watch_limits_default(), &err);
        pchie_tesla_step p = honest40.steps[0];
        p.step_index = n;
        p.interval_index = (uint32_t)(n / big_i.I);
        pchie_tesla_watcher_accept_step(&w, &p);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(r.gap_count == n + 1 && r.n_gaps == PCHIE_TESLA_MAX_GAP_INDICES && r.gaps && r.gaps[0] == 0 && !r.all_verified,
              "watcher: all 16.7M unreleased steps are counted, only the first 1024 are listed (bounded gap report)");
        check(r.n_flags <= 1024 && has_flag(&r, PCHIE_TESLA_GAP), "watcher: the gap flags stay bounded too");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        pchie_tesla_schedule big_i = {PCHIE_TESLA_MAX_I, 2};
        pchie_tesla_watcher w;
        const char *err = "";
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, big_i, pchie_tesla_watch_limits_default(), &err);
        pchie_tesla_step p = honest40.steps[0];
        p.step_index = 268435455ull;
        p.interval_index = (uint32_t)(p.step_index / big_i.I);
        pchie_tesla_watcher_accept_step(&w, &p);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(has_flag(&r, PCHIE_TESLA_OUT_OF_RANGE) && r.n_gaps == 0 && r.gap_count == 0 && !r.all_verified,
              "watcher: Helia's step 268435455 at I = 65536 is out of range (no 2.4 GB of seen set and gaps)");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        built_stream big;
        if (!build_honest((uint64_t)4096 * 8, "full-length", &big)) {
            check(false, "watcher: a full-length 4096-interval stream verifies under the default limits");
        } else {
            struct timespec t0, t1;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            pchie_tesla_watch_result r;
            pchie_tesla_watch_result_init(&r);
            (void)watch_honest_like(&big, NULL, NULL, -1, -1, NULL, false, NULL, false, &r);
            clock_gettime(CLOCK_MONOTONIC, &t1);
            const double ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
            printf("       full-length stream (%zu steps, %zu keys) watched in %.0f ms\n", big.n_steps,
                   big.n_on + big.n_trail, ms);
            check(r.all_verified && r.n_released == big.n_steps,
                  "watcher: a full-length 4096-interval stream verifies under the default limits");
            pchie_tesla_watch_result_free(&r);
            built_free(&big);
        }
    }
    {
        pchie_tesla_watcher w;
        const char *err = "";
        (void)pchie_tesla_watcher_init(&w, honest40.commitment, 32, honest40.sch, pchie_tesla_watch_limits_default(), &err);
        for (size_t i = 0; i < honest40.n_steps; ++i) pchie_tesla_watcher_accept_step(&w, &honest40.steps[i]);
        pchie_tesla_watcher_note_end_of_steps(&w);
        for (size_t i = 0; i < honest40.n_trail; ++i) pchie_tesla_watcher_accept_disclosure(&w, &honest40.trailing[i]);
        pchie_tesla_watch_result r;
        pchie_tesla_watch_result_init(&r);
        (void)pchie_tesla_watcher_finish(&w, &r);
        check(r.all_verified && r.n_released == 40, "watcher: with every on-schedule key lost, the trailing keys alone verify all 40 steps");
        pchie_tesla_watch_result_free(&r);
        pchie_tesla_watcher_free(&w);
    }
    {
        pchie_tesla_watcher w1, w2, w3;
        const char *err = "";
        pchie_tesla_watch_limits lim = pchie_tesla_watch_limits_default();
        (void)pchie_tesla_watcher_init(&w1, honest40.commitment, 32, honest40.sch, lim, &err);
        (void)pchie_tesla_watcher_init(&w2, honest40.commitment, 32, honest40.sch, lim, &err);
        {
            pchie_tesla_watcher *ws[2] = {&w1, &w2};
            for (int wi = 0; wi < 2; ++wi) {
                pchie_tesla_watcher *w = ws[wi];
                size_t k = 0;
                for (size_t i = 0; i < honest40.n_steps; ++i) {
                    pchie_tesla_watcher_accept_step(w, &honest40.steps[i]);
                    while (k < honest40.n_on && honest40.disclose_after_step[k] == i) {
                        pchie_tesla_watcher_accept_disclosure(w, &honest40.on_schedule[k]);
                        pchie_tesla_watcher_accept_disclosure(w, &honest40.on_schedule[k]);
                        ++k;
                    }
                }
                pchie_tesla_watcher_note_end_of_steps(w);
                for (size_t i = 0; i < honest40.n_trail; ++i) {
                    pchie_tesla_watcher_accept_disclosure(w, &honest40.trailing[i]);
                    pchie_tesla_watcher_accept_disclosure(w, &honest40.trailing[i]);
                }
            }
        }
        pchie_tesla_watch_result r1;
        pchie_tesla_watch_result_init(&r1);
        (void)pchie_tesla_watcher_finish(&w1, &r1);
        check(r1.all_verified && r1.n_released == 40 && r1.n_flags == 0, "watcher: an exact repeat of an honest key is harmless");

        pchie_tesla_disclosure swapped;
        memset(&swapped, 0, sizeof swapped);
        swapped.interval_index = 0;
        sha_s("not the key for interval 0", swapped.key);
        pchie_tesla_watcher_accept_disclosure(&w2, &swapped);
        pchie_tesla_watch_result r2;
        pchie_tesla_watch_result_init(&r2);
        (void)pchie_tesla_watcher_finish(&w2, &r2);
        check(has_flag(&r2, PCHIE_TESLA_WRONG_KEY) && !r2.authentic && !r2.all_verified,
              "watcher: a different key for an interval already known is refused (wrong key)");

        (void)pchie_tesla_watcher_init(&w3, honest40.commitment, 32, honest40.sch, lim, &err);
        for (size_t i = 0; i < 24; ++i) pchie_tesla_watcher_accept_step(&w3, &honest40.steps[i]);
        pchie_tesla_watcher_accept_disclosure(&w3, &honest40.on_schedule[0]);
        pchie_tesla_disclosure above;
        memset(&above, 0, sizeof above);
        above.interval_index = 4;
        sha_s("does not hash down to K_0", above.key);
        pchie_tesla_watcher_accept_disclosure(&w3, &above);
        pchie_tesla_watch_result r3;
        pchie_tesla_watch_result_init(&r3);
        (void)pchie_tesla_watcher_finish(&w3, &r3);
        check(has_flag(&r3, PCHIE_TESLA_WRONG_KEY) && !r3.authentic && !r3.all_verified,
              "watcher: a key above the known range that does not hash down to the last known key is refused");
        pchie_tesla_watch_result_free(&r1);
        pchie_tesla_watch_result_free(&r2);
        pchie_tesla_watch_result_free(&r3);
        pchie_tesla_watcher_free(&w1);
        pchie_tesla_watcher_free(&w2);
        pchie_tesla_watcher_free(&w3);
    }
    check(h40.all_verified && h36.all_verified, "watcher: honest 40- and 36-step streams still verify with the limits in place");

    /* ---- TESLA seeds: OS random by default, forged or weak seeds refused, dev seed only on request. ---- */
    {
        pchie_stream_auth a, b, dev, f1, f2, f3, g, no, zr;
        pchie_stream_auth_init(&a, pchie_stream_auth_default());
        pchie_stream_auth_init(&b, pchie_stream_auth_default());
        pchie_stream_auth_init(&dev, pchie_stream_auth_dev_insecure());
        pchie_stream_auth_start_tesla(&a, 1, 4096);
        pchie_stream_auth_start_tesla(&b, 1, 4096);
        pchie_stream_auth_start_tesla(&dev, 1, 4096);
        uint8_t dseed[32];
        pchie_tesla_derived_seed(1, dseed);
        pchie_tesla_sender derived;
        const char *err = "";
        (void)pchie_tesla_sender_init(&derived, dseed, 32, 4096, pchie_tesla_schedule_default(), &err);
        uint8_t ca[32], cb[32], cd[32], cder[32];
        const bool ha = pchie_stream_auth_commitment(&a, ca);
        const bool hb = pchie_stream_auth_commitment(&b, cb);
        const bool hd = pchie_stream_auth_commitment(&dev, cd);
        memcpy(cder, derived.chain.commitment, 32);
        check(pchie_stream_auth_tesla_ok(&a) && a.seed_kind == PCHIE_SEED_OS_RANDOM && ha && hb && memcmp(ca, cb, 32) != 0 &&
                  memcmp(ca, cder, 32) != 0,
              "seed: default TESLA draws a fresh OS secret (two runs differ; neither is the maze-seed derivation)");
        check(pchie_stream_auth_tesla_ok(&dev) && dev.seed_kind == PCHIE_SEED_DEV_INSECURE && hd && memcmp(cd, cder, 32) == 0,
              "seed: --tesla-seed dev-insecure gives the deterministic maze-seed chain, and says so");

        uint8_t forged[32];
        pchie_tesla_derived_seed(1, forged);
        pchie_stream_auth_init(&f1, pchie_stream_auth_default());
        (void)pchie_stream_auth_set_secret_seed(&f1, forged, 32);
        pchie_stream_auth_start_tesla(&f1, 1, 4096);
        uint8_t pay[64], seal[32];
        pchie_chain_record r0;
        rec_make(0, &r0, pay, NULL);
        sha_s("seal", seal);
        pchie_stream_auth_on_append(&f1, seal, 32, &r0);
        uint8_t cf1[32];
        check(!pchie_stream_auth_tesla_ok(&f1) && strstr(f1.tesla_err, "refused") && !pchie_stream_auth_commitment(&f1, cf1) &&
                  f1.packets.len == 0 && f1.seed_kind == PCHIE_SEED_NONE,
              "seed: an installed seed equal to the public maze-seed derivation is refused (no stream emitted)");

        uint8_t shortseed[16], flat[32];
        memset(shortseed, 0x5a, 16);
        memset(flat, 0, 32);
        pchie_stream_auth_init(&f2, pchie_stream_auth_default());
        pchie_stream_auth_init(&f3, pchie_stream_auth_default());
        (void)pchie_stream_auth_set_secret_seed(&f2, shortseed, 16);
        (void)pchie_stream_auth_set_secret_seed(&f3, flat, 32);
        pchie_stream_auth_start_tesla(&f2, 1, 4096);
        pchie_stream_auth_start_tesla(&f3, 1, 4096);
        uint8_t c2[32], c3[32];
        check(!pchie_stream_auth_tesla_ok(&f2) && !pchie_stream_auth_tesla_ok(&f3) && !pchie_stream_auth_commitment(&f2, c2) &&
                  !pchie_stream_auth_commitment(&f3, c3),
              "seed: short and repeated-byte seeds are refused");

        uint8_t good[32];
        sha_s("a secret the caller holds", good);
        pchie_stream_auth_init(&g, pchie_stream_auth_default());
        (void)pchie_stream_auth_set_secret_seed(&g, good, 32);
        pchie_stream_auth_start_tesla(&g, 1, 4096);
        uint8_t cg[32];
        check(pchie_stream_auth_tesla_ok(&g) && g.seed_kind == PCHIE_SEED_INSTALLED && pchie_stream_auth_commitment(&g, cg),
              "seed: a strong caller-installed secret is accepted");

        pchie_stream_auth_init(&no, pchie_stream_auth_default());
        pchie_stream_auth_init(&zr, pchie_stream_auth_default());
        no.random_source = tesla_test_no_rng;
        zr.random_source = tesla_test_zero_rng;
        pchie_stream_auth_start_tesla(&no, 1, 4096);
        pchie_stream_auth_start_tesla(&zr, 1, 4096);
        uint8_t cn[32], cz[32];
        check(!pchie_stream_auth_tesla_ok(&no) && strstr(no.tesla_err, "OS random") && !pchie_stream_auth_commitment(&no, cn) &&
                  !pchie_stream_auth_tesla_ok(&zr) && !pchie_stream_auth_commitment(&zr, cz),
              "seed: with no OS random generator (or one that returns zeros) TESLA fails closed, never falls back");

        char *av_dev[] = {(char *)"x", (char *)"--tesla-seed", (char *)"dev-insecure"};
        char *av_os[] = {(char *)"x", (char *)"--tesla-seed", (char *)"os"};
        char *av_bad[] = {(char *)"x", (char *)"--tesla-seed", (char *)"maze"};
        const pchie_stream_auth_parse pd = pchie_parse_stream_auth_flags(3, av_dev);
        const pchie_stream_auth_parse po = pchie_parse_stream_auth_flags(3, av_os);
        pchie_stream_auth_flags def = {0};
        check(pd.ok && pd.flags.tesla_dev_insecure_seed && pd.flags.tesla && po.ok && !po.flags.tesla_dev_insecure_seed &&
                  !pchie_parse_stream_auth_flags(3, av_bad).ok && !def.tesla_dev_insecure_seed,
              "flags: --tesla-seed os|dev-insecure; the default is the OS secret");

        pchie_headless_maze mz1, mz2, mzd;
        pchie_hash_chain ch1, ch2, chd;
        pchie_maze_result o1, o2, od;
        (void)pchie_hm_init(&mz1, 1, 16, 16);
        (void)pchie_hm_init(&mz2, 1, 16, 16);
        (void)pchie_hm_init(&mzd, 1, 16, 16);
        mz1.search_budget = mz2.search_budget = mzd.search_budget = 16;
        mz1.stream_auth = mz2.stream_auth = pchie_stream_auth_default();
        mzd.stream_auth = pchie_stream_auth_dev_insecure();
        pchie_chain_init_sha256(&ch1);
        pchie_chain_init_sha256(&ch2);
        pchie_chain_init_sha256(&chd);
        pchie_maze_result_init(&o1);
        pchie_maze_result_init(&o2);
        pchie_maze_result_init(&od);
        (void)pchie_hm_run_unit(&mz1, "", &ch1, &o1);
        (void)pchie_hm_run_unit(&mz2, "", &ch2, &o2);
        (void)pchie_hm_run_unit(&mzd, "", &chd, &od);
        uint8_t h1[32], h2[32], hdch[32];
        (void)pchie_chain_head(&ch1, h1);
        (void)pchie_chain_head(&ch2, h2);
        (void)pchie_chain_head(&chd, hdch);
        check(o1.auth.tesla_seed_kind == PCHIE_SEED_OS_RANDOM && !o1.auth.tesla_err[0] && o1.auth.has_commitment &&
                  memcmp(o1.auth.tesla_commitment, o2.auth.tesla_commitment, 32) != 0 &&
                  od.auth.tesla_seed_kind == PCHIE_SEED_DEV_INSECURE,
              "maze: default runs carry an OS-secret TESLA commitment (fresh per run); dev-insecure only when asked");
        const bool acts = o1.n_actions == od.n_actions &&
                          (o1.n_actions == 0 || memcmp(o1.actions, od.actions, o1.n_actions * sizeof(int32_t)) == 0);
        check(memcmp(h1, h2, 32) == 0 && memcmp(h1, hdch, 32) == 0 && acts,
              "neutrality: the TESLA seed source never moves the official actions or chain head");
        pchie_maze_result_free(&o1);
        pchie_maze_result_free(&o2);
        pchie_maze_result_free(&od);
        pchie_chain_destroy(&ch1);
        pchie_chain_destroy(&ch2);
        pchie_chain_destroy(&chd);
        pchie_hm_free(&mz1);
        pchie_hm_free(&mz2);
        pchie_hm_free(&mzd);
        pchie_tesla_sender_free(&derived);
        pchie_stream_auth_free(&a);
        pchie_stream_auth_free(&b);
        pchie_stream_auth_free(&dev);
        pchie_stream_auth_free(&f1);
        pchie_stream_auth_free(&f2);
        pchie_stream_auth_free(&f3);
        pchie_stream_auth_free(&g);
        pchie_stream_auth_free(&no);
        pchie_stream_auth_free(&zr);
    }
