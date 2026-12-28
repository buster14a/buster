p='src/buster/compiler/unit.c'
s=open(p).read()
i=s.index('static bool wf_compile_memory(WfEngine* eng, bool timed)')
h,t=s[:i],s[i:]
old='''            const uint32_t ps_lex = wf_perf_push(eng, WF_STG_LEX);
'''
assert t.count(old)==1
t=t.replace(old,'''            const uint32_t dbg_d = eng->inc_depth;
            const uint64_t dbg_p = eng->lex_pos;
            const uint32_t dbg_po = eng->inc_stack[dbg_d].file_path_off, dbg_pl = eng->inc_stack[dbg_d].file_path_len, dbg_ss = eng->inc_stack[dbg_d].src_start;
'''+old)
old='''            const uint64_t t1 = timed ? wf_now_ns() : 0u;
            wf_perf_pop(eng, ps_lex);
'''
assert t.count(old)==1
t=t.replace(old,old+'''            if (eng->pre_trace)
            {
                fprintf(stderr, "lex: d%u %.*s from %u toks %u rec %u\\n", dbg_d, (int)dbg_pl, (const char*)eng->src + dbg_po, (unsigned)(dbg_p - dbg_ss), use_raw ? raw_end : n - fill, eng->hdr_rec_active);
            }
''')
t=t.replace('''    wf_dm_begin_unit(eng);
''','''    wf_dm_begin_unit(eng);
    if (eng->pre_trace)
    {
        fprintf(stderr, "unit: %.*s\\n", (int)eng->inc_stack[0].file_path_len, (const char*)eng->src + eng->inc_stack[0].file_path_off);
    }
''',1)
open(p,'w').write(h+t)
p='src/buster/compiler/pp.c'
s=open(p).read()
old2='''                if (match)
                {
                    result = v;
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                result = NULL;
            }
'''
assert s.count(old2)==1
s=s.replace(old2,'''                if (!match && eng->pre_trace)
                {
                    const uint32_t dep_n = v->ip_count != 0u ? pool->ips[v->ip_start].dep_end : v->dep_count;
                    const uint32_t sym_n = v->ip_count != 0u ? pool->ips[v->ip_start].sym_end : v->sym_count;
                    const int32_t hi_ = wf_vfs_ino_find(eng, dev, ino);
                    const int32_t hj_ = wf_vfs_ino_find(eng, ~dev, ino >> 24);
                    const int32_t hh = hi_ >= 0 ? hi_ : hj_;
                    fprintf(stderr, "miss: %s%.*s v%u", hi_ >= 0 ? "" : "tail ", hh >= 0 ? (int)eng->vfs_entries[hh].path_len : 1, hh >= 0 ? (const char*)eng->src + eng->vfs_entries[hh].path_off : "?", vidx);
                    for (uint32_t i = 0u; i < dep_n; i += 1u)
                    {
                        const WfHdrDep* const d = &pool->deps[v->dep_start + i];
                        const uint32_t id = d->batch_id;
                        const bool def = id != 0u && ((eng->is_defined_bits[id >> 6] >> (id & 63u)) & 1u) != 0u;
                        uint64_t dh = 0u;
                        (void)(def && wf_mac_hash_of(eng, id, &dh));
                        if ((d->kind == 0u && def) || (d->kind != 0u && !def) || (d->kind == 1u && dh != d->def_hash))
                        {
                            fprintf(stderr, " %.*s:%u%u", d->name_len, (const char*)pool->strs + d->name_off, d->kind, def);
                        }
                    }
                    for (uint32_t i = 0u; i < sym_n; i += 1u)
                    {
                        const WfHdrSym* const d = &pool->syms[v->sym_start + i];
                        const uint32_t id = d->batch_id;
                        if (d->must_not_be_macro && id != 0u && ((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u)
                        {
                            fprintf(stderr, " sym %.*s", d->name_len, (const char*)pool->strs + d->name_off);
                        }
                    }
                    fprintf(stderr, "\\n");
                }
'''+old2)
s=s.replace('''static void wf_hdr_rec_abort_cold(WfEngine* eng)
{
''','''static void wf_hdr_rec_abort_cold(WfEngine* eng)
{
    if (eng->pre_trace && eng->hdr_rec_active && eng->hdr_rec != NULL && !eng->hdr_rec->aborted)
    {
        fprintf(stderr, "abort: %.*s\\n", (int)eng->inc_stack[eng->inc_depth].file_path_len, (const char*)eng->src + eng->inc_stack[eng->inc_depth].file_path_off);
    }
''',1)
open(p,'w').write(s)
p='src/buster/compiler/pp.c'
s=open(p).read()
old='''    eng->dm->stat_handed += 1u;
'''
assert s.count(old)==1
s=s.replace(old,old+'''    if (eng->pre_trace)
    {
        const WfDmLevel* const t = &st[n - 1u];
        const int32_t vi_ = wf_vfs_ino_find(eng, t->root->dev, t->root->ino);
        const WfHdrIncPoint* const ip_ = t->next < t->v->ip_count ? &eng->hdr_pool->ips[t->v->ip_start + t->next] : NULL;
        const WfVfsEntry* const ch_ = ip_ != NULL && ip_->cached_vidx_plus1 != 0u ? &eng->vfs_entries[ip_->cached_vidx_plus1 - 1u] : NULL;
        const WfDmHdr* const h_ = ch_ != NULL ? &eng->dm->hdrs[ip_->cached_vidx_plus1 - 1u] : NULL;
        fprintf(stderr, "handover: step %u done %u at %.*s ip %u/%u child %.*s cached %u ready %d cond %d follow %u pathok %d\\n", step, seg_done,
                vi_ >= 0 ? (int)eng->vfs_entries[vi_].path_len : 1, vi_ >= 0 ? (const char*)eng->src + eng->vfs_entries[vi_].path_off : "?", t->next, t->v->ip_count,
                ch_ != NULL ? (int)ch_->path_len : 1, ch_ != NULL ? (const char*)eng->src + ch_->path_off : "?", ip_ != NULL ? ip_->cached_vidx_plus1 : 0u,
                h_ != NULL ? h_->ready : -1, h_ != NULL && h_->ready ? eng->hdr_pool->ino_ht[h_->slot].cond_state : -1, eng->dm->cond, ip_ != NULL ? (ip_->cached_is_angled != 0u || ip_->parent_path_off == t->path_off) : -1);
    }
''')
open(p,'w').write(s)
