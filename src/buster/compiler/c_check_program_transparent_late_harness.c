// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Independent Clang callees and callers for late transparent-union classification. Separate nominal tags make each
// expected convention explicit in the oracle; the tested unit applies its attributes later to the same tag instead.
#define BUSTER_CHECK_TEST_TRANSPARENT_LATE \
    "typedef union{struct{float x,y;}p;struct{int a,b;}q;}ExternalLatePlain;" \
    "typedef union __attribute__((aligned(32))){struct{float x,y;}p;struct{int a,b;}q;}ExternalLateOwn;" \
    "typedef union __attribute__((transparent_union)){struct{float x,y;}p;struct{int a,b;}q;}ExternalLateNew;" \
    "typedef union __attribute__((transparent_union,aligned(32))){struct{float x,y;}p;struct{int a,b;}q;}ExternalLateNewOwn;" \
    "unsigned long external_late_plain(ExternalLatePlain u){return (unsigned long)(u.q.a*17+u.q.b*31);}" \
    "unsigned long external_late_own(ExternalLateOwn u){return (unsigned long)(u.q.a*19+u.q.b*37);}" \
    "long external_late_changed(int k,ExternalLateNew u){return k+u.q.a*23+u.q.b*41;}" \
    "long external_late_changed_own(int k,ExternalLateNewOwn u){return k+u.q.a*29+u.q.b*43;}" \
    "unsigned long external_late_plain_apply(unsigned long(*f)(ExternalLatePlain),int n){ExternalLatePlain u={.q={n,n+2}};return f(u);}" \
    "unsigned long external_late_own_apply(unsigned long(*f)(ExternalLateOwn),int n){ExternalLateOwn u={.q={n,n+3}};return f(u);}" \
    "long external_late_changed_apply(long(*f)(int,ExternalLateNew),int n){ExternalLateNew u={.q={n,n+4}};return f(7,u);}" \
    "long external_late_changed_own_apply(long(*f)(int,ExternalLateNewOwn),int n){ExternalLateNewOwn u={.q={n,n+5}};return f(11,u);}" \
    "unsigned long external_late_var_plain(ExternalLatePlain u,...){return external_late_plain(u);}" \
    "unsigned long external_late_var_new(ExternalLateNew u,...){return (unsigned long)(u.q.a*47+u.q.b*53);}" \
    "unsigned long external_late_var_own(ExternalLateOwn u,...){return external_late_own(u);}" \
    "unsigned long external_late_var_new_own(ExternalLateNewOwn u,...){return (unsigned long)(u.q.a*59+u.q.b*61);}" \
    "unsigned long external_late_tail_plain(int k,ExternalLatePlain u){return k+external_late_plain(u);}" \
    "unsigned long external_late_tail_own(int k,ExternalLateOwn u){return k+external_late_own(u);}" \
    "unsigned long external_late_zero(ExternalLateNew u){return (unsigned long)(u.q.a*67+u.q.b*71);}" \
    "unsigned long external_late_zero_own(ExternalLateNewOwn u){return (unsigned long)(u.q.a*73+u.q.b*79);}" \
    "unsigned long external_late_escape_plain(ExternalLatePlain u,int*p){return (unsigned long)(u.q.a*83+u.q.b*89+*p*97);}" \
    "unsigned long external_late_escape_new(ExternalLateNew u,int*p){return (unsigned long)(u.q.a*101+u.q.b*103+*p*107);}" \
    "static unsigned external_late_dump_sum;" \
    "void external_late_dump_reset(void){external_late_dump_sum=0;}" \
    "unsigned external_late_dump_result(void){return external_late_dump_sum;}" \
    "static int external_late_dump_fold(int a,int b,const char*f){external_late_dump_sum=" \
    "external_late_dump_sum*16777619u^(unsigned)a*17u^(unsigned)b*31u^(unsigned char)*f;return 0;}" \
    "int external_late_dump_plain(ExternalLatePlain u,const char*f,...){return external_late_dump_fold(u.q.a,u.q.b,f);}" \
    "int external_late_dump_own(ExternalLateOwn u,const char*f,...){return external_late_dump_fold(u.q.a,u.q.b,f);}" \
    "int external_late_dump_new(ExternalLateNew u,const char*f,...){return external_late_dump_fold(u.q.a,u.q.b,f);}" \
    "int external_late_dump_new_own(ExternalLateNewOwn u,const char*f,...){return external_late_dump_fold(u.q.a,u.q.b,f);}" \
    "int external_late_dump_tail(ExternalLatePlain u,...){va_list a;va_start(a,u);int bits=va_arg(a,int);" \
    "const int*p=va_arg(a,const int*);const char*f=va_arg(a,const char*);va_end(a);return external_late_dump_fold(u.q.a+bits,u.q.b+*p,f);}" \
    "int external_late_dump_many(ExternalLateNewOwn a,ExternalLateNewOwn b,ExternalLateNewOwn c,ExternalLateNewOwn d," \
    "ExternalLateNewOwn e,ExternalLateNewOwn g,ExternalLateNewOwn h,ExternalLateNewOwn i,ExternalLateNewOwn j,const char*f,...){" \
    "ExternalLateNewOwn v[]={a,b,c,d,e,g,h,i,j};for(int k=0;k<9;k++)external_late_dump_fold(v[k].q.a,v[k].q.b,f);return 0;}" \
    "typedef union __attribute__((transparent_union,aligned(32))){int value;unsigned bits;}ExternalDumpScalar;" \
    "int external_late_dump_scalar(ExternalDumpScalar a,ExternalDumpScalar b,ExternalDumpScalar c,ExternalDumpScalar d," \
    "ExternalDumpScalar e,ExternalDumpScalar g,ExternalDumpScalar h,const char*f,...){" \
    "ExternalDumpScalar v[]={a,b,c,d,e,g,h};for(int k=0;k<7;k++)external_late_dump_fold(v[k].value,k,f);return 0;}"
