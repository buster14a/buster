// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Macro chains past the 63-identifier hide sets the wavefront once allowed (#5372): every expansion inside a chain
// carries the hide set of all the levels above it, so a chain d levels deep needs a hide set of d identifiers. Each
// chain's deepest macro names its top one, which the hide set must still hold after 300 levels (past the 255 from
// which a hide set takes a descriptor), so it stays an identifier. Parenthesized chains stay below 256 nested
// parentheses (#5373). The chains were written by a loop; comments give clang's values.

// 1. Object-like, 300 levels: R300 -> R299 + 1 -> ... -> R000 -> R300, which names the variable. Entered at R150,
// the chain runs through R000 and R300 back to R150, which names the other.
static int R300 = 7;
static int R150 = 1;
// And 26 names in it, for the last case.
enum
{
    R237 = 1,
    R238 = 2,
    R239 = 3,
    R240 = 4,
    R241 = 5,
    R242 = 6,
    R243 = 7,
    R244 = 8,
    R245 = 9,
    R246 = 10,
    R247 = 11,
    R248 = 12,
    R249 = 13,
    R250 = 14,
    R251 = 15,
    R252 = 16,
    R253 = 17,
    R254 = 18,
    R255 = 19,
    R256 = 20,
    R257 = 21,
    R258 = 22,
    R259 = 23,
    R260 = 24,
    R261 = 25,
    R262 = 26,
};
#define R000 HC_END
#define HC_END R300
#define R001 R000 + 1
#define R002 R001 + 1
#define R003 R002 + 1
#define R004 R003 + 1
#define R005 R004 + 1
#define R006 R005 + 1
#define R007 R006 + 1
#define R008 R007 + 1
#define R009 R008 + 1
#define R010 R009 + 1
#define R011 R010 + 1
#define R012 R011 + 1
#define R013 R012 + 1
#define R014 R013 + 1
#define R015 R014 + 1
#define R016 R015 + 1
#define R017 R016 + 1
#define R018 R017 + 1
#define R019 R018 + 1
#define R020 R019 + 1
#define R021 R020 + 1
#define R022 R021 + 1
#define R023 R022 + 1
#define R024 R023 + 1
#define R025 R024 + 1
#define R026 R025 + 1
#define R027 R026 + 1
#define R028 R027 + 1
#define R029 R028 + 1
#define R030 R029 + 1
#define R031 R030 + 1
#define R032 R031 + 1
#define R033 R032 + 1
#define R034 R033 + 1
#define R035 R034 + 1
#define R036 R035 + 1
#define R037 R036 + 1
#define R038 R037 + 1
#define R039 R038 + 1
#define R040 R039 + 1
#define R041 R040 + 1
#define R042 R041 + 1
#define R043 R042 + 1
#define R044 R043 + 1
#define R045 R044 + 1
#define R046 R045 + 1
#define R047 R046 + 1
#define R048 R047 + 1
#define R049 R048 + 1
#define R050 R049 + 1
#define R051 R050 + 1
#define R052 R051 + 1
#define R053 R052 + 1
#define R054 R053 + 1
#define R055 R054 + 1
#define R056 R055 + 1
#define R057 R056 + 1
#define R058 R057 + 1
#define R059 R058 + 1
#define R060 R059 + 1
#define R061 R060 + 1
#define R062 R061 + 1
#define R063 R062 + 1
#define R064 R063 + 1
#define R065 R064 + 1
#define R066 R065 + 1
#define R067 R066 + 1
#define R068 R067 + 1
#define R069 R068 + 1
#define R070 R069 + 1
#define R071 R070 + 1
#define R072 R071 + 1
#define R073 R072 + 1
#define R074 R073 + 1
#define R075 R074 + 1
#define R076 R075 + 1
#define R077 R076 + 1
#define R078 R077 + 1
#define R079 R078 + 1
#define R080 R079 + 1
#define R081 R080 + 1
#define R082 R081 + 1
#define R083 R082 + 1
#define R084 R083 + 1
#define R085 R084 + 1
#define R086 R085 + 1
#define R087 R086 + 1
#define R088 R087 + 1
#define R089 R088 + 1
#define R090 R089 + 1
#define R091 R090 + 1
#define R092 R091 + 1
#define R093 R092 + 1
#define R094 R093 + 1
#define R095 R094 + 1
#define R096 R095 + 1
#define R097 R096 + 1
#define R098 R097 + 1
#define R099 R098 + 1
#define R100 R099 + 1
#define R101 R100 + 1
#define R102 R101 + 1
#define R103 R102 + 1
#define R104 R103 + 1
#define R105 R104 + 1
#define R106 R105 + 1
#define R107 R106 + 1
#define R108 R107 + 1
#define R109 R108 + 1
#define R110 R109 + 1
#define R111 R110 + 1
#define R112 R111 + 1
#define R113 R112 + 1
#define R114 R113 + 1
#define R115 R114 + 1
#define R116 R115 + 1
#define R117 R116 + 1
#define R118 R117 + 1
#define R119 R118 + 1
#define R120 R119 + 1
#define R121 R120 + 1
#define R122 R121 + 1
#define R123 R122 + 1
#define R124 R123 + 1
#define R125 R124 + 1
#define R126 R125 + 1
#define R127 R126 + 1
#define R128 R127 + 1
#define R129 R128 + 1
#define R130 R129 + 1
#define R131 R130 + 1
#define R132 R131 + 1
#define R133 R132 + 1
#define R134 R133 + 1
#define R135 R134 + 1
#define R136 R135 + 1
#define R137 R136 + 1
#define R138 R137 + 1
#define R139 R138 + 1
#define R140 R139 + 1
#define R141 R140 + 1
#define R142 R141 + 1
#define R143 R142 + 1
#define R144 R143 + 1
#define R145 R144 + 1
#define R146 R145 + 1
#define R147 R146 + 1
#define R148 R147 + 1
#define R149 R148 + 1
#define R150 R149 + 1
#define R151 R150 + 1
#define R152 R151 + 1
#define R153 R152 + 1
#define R154 R153 + 1
#define R155 R154 + 1
#define R156 R155 + 1
#define R157 R156 + 1
#define R158 R157 + 1
#define R159 R158 + 1
#define R160 R159 + 1
#define R161 R160 + 1
#define R162 R161 + 1
#define R163 R162 + 1
#define R164 R163 + 1
#define R165 R164 + 1
#define R166 R165 + 1
#define R167 R166 + 1
#define R168 R167 + 1
#define R169 R168 + 1
#define R170 R169 + 1
#define R171 R170 + 1
#define R172 R171 + 1
#define R173 R172 + 1
#define R174 R173 + 1
#define R175 R174 + 1
#define R176 R175 + 1
#define R177 R176 + 1
#define R178 R177 + 1
#define R179 R178 + 1
#define R180 R179 + 1
#define R181 R180 + 1
#define R182 R181 + 1
#define R183 R182 + 1
#define R184 R183 + 1
#define R185 R184 + 1
#define R186 R185 + 1
#define R187 R186 + 1
#define R188 R187 + 1
#define R189 R188 + 1
#define R190 R189 + 1
#define R191 R190 + 1
#define R192 R191 + 1
#define R193 R192 + 1
#define R194 R193 + 1
#define R195 R194 + 1
#define R196 R195 + 1
#define R197 R196 + 1
#define R198 R197 + 1
#define R199 R198 + 1
#define R200 R199 + 1
#define R201 R200 + 1
#define R202 R201 + 1
#define R203 R202 + 1
#define R204 R203 + 1
#define R205 R204 + 1
#define R206 R205 + 1
#define R207 R206 + 1
#define R208 R207 + 1
#define R209 R208 + 1
#define R210 R209 + 1
#define R211 R210 + 1
#define R212 R211 + 1
#define R213 R212 + 1
#define R214 R213 + 1
#define R215 R214 + 1
#define R216 R215 + 1
#define R217 R216 + 1
#define R218 R217 + 1
#define R219 R218 + 1
#define R220 R219 + 1
#define R221 R220 + 1
#define R222 R221 + 1
#define R223 R222 + 1
#define R224 R223 + 1
#define R225 R224 + 1
#define R226 R225 + 1
#define R227 R226 + 1
#define R228 R227 + 1
#define R229 R228 + 1
#define R230 R229 + 1
#define R231 R230 + 1
#define R232 R231 + 1
#define R233 R232 + 1
#define R234 R233 + 1
#define R235 R234 + 1
#define R236 R235 + 1
#define R237 R236 + 1
#define R238 R237 + 1
#define R239 R238 + 1
#define R240 R239 + 1
#define R241 R240 + 1
#define R242 R241 + 1
#define R243 R242 + 1
#define R244 R243 + 1
#define R245 R244 + 1
#define R246 R245 + 1
#define R247 R246 + 1
#define R248 R247 + 1
#define R249 R248 + 1
#define R250 R249 + 1
#define R251 R250 + 1
#define R252 R251 + 1
#define R253 R252 + 1
#define R254 R253 + 1
#define R255 R254 + 1
#define R256 R255 + 1
#define R257 R256 + 1
#define R258 R257 + 1
#define R259 R258 + 1
#define R260 R259 + 1
#define R261 R260 + 1
#define R262 R261 + 1
#define R263 R262 + 1
#define R264 R263 + 1
#define R265 R264 + 1
#define R266 R265 + 1
#define R267 R266 + 1
#define R268 R267 + 1
#define R269 R268 + 1
#define R270 R269 + 1
#define R271 R270 + 1
#define R272 R271 + 1
#define R273 R272 + 1
#define R274 R273 + 1
#define R275 R274 + 1
#define R276 R275 + 1
#define R277 R276 + 1
#define R278 R277 + 1
#define R279 R278 + 1
#define R280 R279 + 1
#define R281 R280 + 1
#define R282 R281 + 1
#define R283 R282 + 1
#define R284 R283 + 1
#define R285 R284 + 1
#define R286 R285 + 1
#define R287 R286 + 1
#define R288 R287 + 1
#define R289 R288 + 1
#define R290 R289 + 1
#define R291 R290 + 1
#define R292 R291 + 1
#define R293 R292 + 1
#define R294 R293 + 1
#define R295 R294 + 1
#define R296 R295 + 1
#define R297 R296 + 1
#define R298 R297 + 1
#define R299 R298 + 1
#define R300 R299 + 1

// 2. Function-like, 300 levels, ending in the function the top macro names.
static int G300(int x) { return x * 2; }
static int G064(int x) { return x + 3; }
#define G000(x) G300(x)
#define G001(x) G000(x) + 1
#define G002(x) G001(x) + 1
#define G003(x) G002(x) + 1
#define G004(x) G003(x) + 1
#define G005(x) G004(x) + 1
#define G006(x) G005(x) + 1
#define G007(x) G006(x) + 1
#define G008(x) G007(x) + 1
#define G009(x) G008(x) + 1
#define G010(x) G009(x) + 1
#define G011(x) G010(x) + 1
#define G012(x) G011(x) + 1
#define G013(x) G012(x) + 1
#define G014(x) G013(x) + 1
#define G015(x) G014(x) + 1
#define G016(x) G015(x) + 1
#define G017(x) G016(x) + 1
#define G018(x) G017(x) + 1
#define G019(x) G018(x) + 1
#define G020(x) G019(x) + 1
#define G021(x) G020(x) + 1
#define G022(x) G021(x) + 1
#define G023(x) G022(x) + 1
#define G024(x) G023(x) + 1
#define G025(x) G024(x) + 1
#define G026(x) G025(x) + 1
#define G027(x) G026(x) + 1
#define G028(x) G027(x) + 1
#define G029(x) G028(x) + 1
#define G030(x) G029(x) + 1
#define G031(x) G030(x) + 1
#define G032(x) G031(x) + 1
#define G033(x) G032(x) + 1
#define G034(x) G033(x) + 1
#define G035(x) G034(x) + 1
#define G036(x) G035(x) + 1
#define G037(x) G036(x) + 1
#define G038(x) G037(x) + 1
#define G039(x) G038(x) + 1
#define G040(x) G039(x) + 1
#define G041(x) G040(x) + 1
#define G042(x) G041(x) + 1
#define G043(x) G042(x) + 1
#define G044(x) G043(x) + 1
#define G045(x) G044(x) + 1
#define G046(x) G045(x) + 1
#define G047(x) G046(x) + 1
#define G048(x) G047(x) + 1
#define G049(x) G048(x) + 1
#define G050(x) G049(x) + 1
#define G051(x) G050(x) + 1
#define G052(x) G051(x) + 1
#define G053(x) G052(x) + 1
#define G054(x) G053(x) + 1
#define G055(x) G054(x) + 1
#define G056(x) G055(x) + 1
#define G057(x) G056(x) + 1
#define G058(x) G057(x) + 1
#define G059(x) G058(x) + 1
#define G060(x) G059(x) + 1
#define G061(x) G060(x) + 1
#define G062(x) G061(x) + 1
#define G063(x) G062(x) + 1
#define G064(x) G063(x) + 1
#define G065(x) G064(x) + 1
#define G066(x) G065(x) + 1
#define G067(x) G066(x) + 1
#define G068(x) G067(x) + 1
#define G069(x) G068(x) + 1
#define G070(x) G069(x) + 1
#define G071(x) G070(x) + 1
#define G072(x) G071(x) + 1
#define G073(x) G072(x) + 1
#define G074(x) G073(x) + 1
#define G075(x) G074(x) + 1
#define G076(x) G075(x) + 1
#define G077(x) G076(x) + 1
#define G078(x) G077(x) + 1
#define G079(x) G078(x) + 1
#define G080(x) G079(x) + 1
#define G081(x) G080(x) + 1
#define G082(x) G081(x) + 1
#define G083(x) G082(x) + 1
#define G084(x) G083(x) + 1
#define G085(x) G084(x) + 1
#define G086(x) G085(x) + 1
#define G087(x) G086(x) + 1
#define G088(x) G087(x) + 1
#define G089(x) G088(x) + 1
#define G090(x) G089(x) + 1
#define G091(x) G090(x) + 1
#define G092(x) G091(x) + 1
#define G093(x) G092(x) + 1
#define G094(x) G093(x) + 1
#define G095(x) G094(x) + 1
#define G096(x) G095(x) + 1
#define G097(x) G096(x) + 1
#define G098(x) G097(x) + 1
#define G099(x) G098(x) + 1
#define G100(x) G099(x) + 1
#define G101(x) G100(x) + 1
#define G102(x) G101(x) + 1
#define G103(x) G102(x) + 1
#define G104(x) G103(x) + 1
#define G105(x) G104(x) + 1
#define G106(x) G105(x) + 1
#define G107(x) G106(x) + 1
#define G108(x) G107(x) + 1
#define G109(x) G108(x) + 1
#define G110(x) G109(x) + 1
#define G111(x) G110(x) + 1
#define G112(x) G111(x) + 1
#define G113(x) G112(x) + 1
#define G114(x) G113(x) + 1
#define G115(x) G114(x) + 1
#define G116(x) G115(x) + 1
#define G117(x) G116(x) + 1
#define G118(x) G117(x) + 1
#define G119(x) G118(x) + 1
#define G120(x) G119(x) + 1
#define G121(x) G120(x) + 1
#define G122(x) G121(x) + 1
#define G123(x) G122(x) + 1
#define G124(x) G123(x) + 1
#define G125(x) G124(x) + 1
#define G126(x) G125(x) + 1
#define G127(x) G126(x) + 1
#define G128(x) G127(x) + 1
#define G129(x) G128(x) + 1
#define G130(x) G129(x) + 1
#define G131(x) G130(x) + 1
#define G132(x) G131(x) + 1
#define G133(x) G132(x) + 1
#define G134(x) G133(x) + 1
#define G135(x) G134(x) + 1
#define G136(x) G135(x) + 1
#define G137(x) G136(x) + 1
#define G138(x) G137(x) + 1
#define G139(x) G138(x) + 1
#define G140(x) G139(x) + 1
#define G141(x) G140(x) + 1
#define G142(x) G141(x) + 1
#define G143(x) G142(x) + 1
#define G144(x) G143(x) + 1
#define G145(x) G144(x) + 1
#define G146(x) G145(x) + 1
#define G147(x) G146(x) + 1
#define G148(x) G147(x) + 1
#define G149(x) G148(x) + 1
#define G150(x) G149(x) + 1
#define G151(x) G150(x) + 1
#define G152(x) G151(x) + 1
#define G153(x) G152(x) + 1
#define G154(x) G153(x) + 1
#define G155(x) G154(x) + 1
#define G156(x) G155(x) + 1
#define G157(x) G156(x) + 1
#define G158(x) G157(x) + 1
#define G159(x) G158(x) + 1
#define G160(x) G159(x) + 1
#define G161(x) G160(x) + 1
#define G162(x) G161(x) + 1
#define G163(x) G162(x) + 1
#define G164(x) G163(x) + 1
#define G165(x) G164(x) + 1
#define G166(x) G165(x) + 1
#define G167(x) G166(x) + 1
#define G168(x) G167(x) + 1
#define G169(x) G168(x) + 1
#define G170(x) G169(x) + 1
#define G171(x) G170(x) + 1
#define G172(x) G171(x) + 1
#define G173(x) G172(x) + 1
#define G174(x) G173(x) + 1
#define G175(x) G174(x) + 1
#define G176(x) G175(x) + 1
#define G177(x) G176(x) + 1
#define G178(x) G177(x) + 1
#define G179(x) G178(x) + 1
#define G180(x) G179(x) + 1
#define G181(x) G180(x) + 1
#define G182(x) G181(x) + 1
#define G183(x) G182(x) + 1
#define G184(x) G183(x) + 1
#define G185(x) G184(x) + 1
#define G186(x) G185(x) + 1
#define G187(x) G186(x) + 1
#define G188(x) G187(x) + 1
#define G189(x) G188(x) + 1
#define G190(x) G189(x) + 1
#define G191(x) G190(x) + 1
#define G192(x) G191(x) + 1
#define G193(x) G192(x) + 1
#define G194(x) G193(x) + 1
#define G195(x) G194(x) + 1
#define G196(x) G195(x) + 1
#define G197(x) G196(x) + 1
#define G198(x) G197(x) + 1
#define G199(x) G198(x) + 1
#define G200(x) G199(x) + 1
#define G201(x) G200(x) + 1
#define G202(x) G201(x) + 1
#define G203(x) G202(x) + 1
#define G204(x) G203(x) + 1
#define G205(x) G204(x) + 1
#define G206(x) G205(x) + 1
#define G207(x) G206(x) + 1
#define G208(x) G207(x) + 1
#define G209(x) G208(x) + 1
#define G210(x) G209(x) + 1
#define G211(x) G210(x) + 1
#define G212(x) G211(x) + 1
#define G213(x) G212(x) + 1
#define G214(x) G213(x) + 1
#define G215(x) G214(x) + 1
#define G216(x) G215(x) + 1
#define G217(x) G216(x) + 1
#define G218(x) G217(x) + 1
#define G219(x) G218(x) + 1
#define G220(x) G219(x) + 1
#define G221(x) G220(x) + 1
#define G222(x) G221(x) + 1
#define G223(x) G222(x) + 1
#define G224(x) G223(x) + 1
#define G225(x) G224(x) + 1
#define G226(x) G225(x) + 1
#define G227(x) G226(x) + 1
#define G228(x) G227(x) + 1
#define G229(x) G228(x) + 1
#define G230(x) G229(x) + 1
#define G231(x) G230(x) + 1
#define G232(x) G231(x) + 1
#define G233(x) G232(x) + 1
#define G234(x) G233(x) + 1
#define G235(x) G234(x) + 1
#define G236(x) G235(x) + 1
#define G237(x) G236(x) + 1
#define G238(x) G237(x) + 1
#define G239(x) G238(x) + 1
#define G240(x) G239(x) + 1
#define G241(x) G240(x) + 1
#define G242(x) G241(x) + 1
#define G243(x) G242(x) + 1
#define G244(x) G243(x) + 1
#define G245(x) G244(x) + 1
#define G246(x) G245(x) + 1
#define G247(x) G246(x) + 1
#define G248(x) G247(x) + 1
#define G249(x) G248(x) + 1
#define G250(x) G249(x) + 1
#define G251(x) G250(x) + 1
#define G252(x) G251(x) + 1
#define G253(x) G252(x) + 1
#define G254(x) G253(x) + 1
#define G255(x) G254(x) + 1
#define G256(x) G255(x) + 1
#define G257(x) G256(x) + 1
#define G258(x) G257(x) + 1
#define G259(x) G258(x) + 1
#define G260(x) G259(x) + 1
#define G261(x) G260(x) + 1
#define G262(x) G261(x) + 1
#define G263(x) G262(x) + 1
#define G264(x) G263(x) + 1
#define G265(x) G264(x) + 1
#define G266(x) G265(x) + 1
#define G267(x) G266(x) + 1
#define G268(x) G267(x) + 1
#define G269(x) G268(x) + 1
#define G270(x) G269(x) + 1
#define G271(x) G270(x) + 1
#define G272(x) G271(x) + 1
#define G273(x) G272(x) + 1
#define G274(x) G273(x) + 1
#define G275(x) G274(x) + 1
#define G276(x) G275(x) + 1
#define G277(x) G276(x) + 1
#define G278(x) G277(x) + 1
#define G279(x) G278(x) + 1
#define G280(x) G279(x) + 1
#define G281(x) G280(x) + 1
#define G282(x) G281(x) + 1
#define G283(x) G282(x) + 1
#define G284(x) G283(x) + 1
#define G285(x) G284(x) + 1
#define G286(x) G285(x) + 1
#define G287(x) G286(x) + 1
#define G288(x) G287(x) + 1
#define G289(x) G288(x) + 1
#define G290(x) G289(x) + 1
#define G291(x) G290(x) + 1
#define G292(x) G291(x) + 1
#define G293(x) G292(x) + 1
#define G294(x) G293(x) + 1
#define G295(x) G294(x) + 1
#define G296(x) G295(x) + 1
#define G297(x) G296(x) + 1
#define G298(x) G297(x) + 1
#define G299(x) G298(x) + 1
#define G300(x) G299(x) + 1

// 3. Function-like and parenthesized, 100 levels.
#define F000(x) (x)
#define F001(x) (F000(x) + 1)
#define F002(x) (F001(x) + 1)
#define F003(x) (F002(x) + 1)
#define F004(x) (F003(x) + 1)
#define F005(x) (F004(x) + 1)
#define F006(x) (F005(x) + 1)
#define F007(x) (F006(x) + 1)
#define F008(x) (F007(x) + 1)
#define F009(x) (F008(x) + 1)
#define F010(x) (F009(x) + 1)
#define F011(x) (F010(x) + 1)
#define F012(x) (F011(x) + 1)
#define F013(x) (F012(x) + 1)
#define F014(x) (F013(x) + 1)
#define F015(x) (F014(x) + 1)
#define F016(x) (F015(x) + 1)
#define F017(x) (F016(x) + 1)
#define F018(x) (F017(x) + 1)
#define F019(x) (F018(x) + 1)
#define F020(x) (F019(x) + 1)
#define F021(x) (F020(x) + 1)
#define F022(x) (F021(x) + 1)
#define F023(x) (F022(x) + 1)
#define F024(x) (F023(x) + 1)
#define F025(x) (F024(x) + 1)
#define F026(x) (F025(x) + 1)
#define F027(x) (F026(x) + 1)
#define F028(x) (F027(x) + 1)
#define F029(x) (F028(x) + 1)
#define F030(x) (F029(x) + 1)
#define F031(x) (F030(x) + 1)
#define F032(x) (F031(x) + 1)
#define F033(x) (F032(x) + 1)
#define F034(x) (F033(x) + 1)
#define F035(x) (F034(x) + 1)
#define F036(x) (F035(x) + 1)
#define F037(x) (F036(x) + 1)
#define F038(x) (F037(x) + 1)
#define F039(x) (F038(x) + 1)
#define F040(x) (F039(x) + 1)
#define F041(x) (F040(x) + 1)
#define F042(x) (F041(x) + 1)
#define F043(x) (F042(x) + 1)
#define F044(x) (F043(x) + 1)
#define F045(x) (F044(x) + 1)
#define F046(x) (F045(x) + 1)
#define F047(x) (F046(x) + 1)
#define F048(x) (F047(x) + 1)
#define F049(x) (F048(x) + 1)
#define F050(x) (F049(x) + 1)
#define F051(x) (F050(x) + 1)
#define F052(x) (F051(x) + 1)
#define F053(x) (F052(x) + 1)
#define F054(x) (F053(x) + 1)
#define F055(x) (F054(x) + 1)
#define F056(x) (F055(x) + 1)
#define F057(x) (F056(x) + 1)
#define F058(x) (F057(x) + 1)
#define F059(x) (F058(x) + 1)
#define F060(x) (F059(x) + 1)
#define F061(x) (F060(x) + 1)
#define F062(x) (F061(x) + 1)
#define F063(x) (F062(x) + 1)
#define F064(x) (F063(x) + 1)
#define F065(x) (F064(x) + 1)
#define F066(x) (F065(x) + 1)
#define F067(x) (F066(x) + 1)
#define F068(x) (F067(x) + 1)
#define F069(x) (F068(x) + 1)
#define F070(x) (F069(x) + 1)
#define F071(x) (F070(x) + 1)
#define F072(x) (F071(x) + 1)
#define F073(x) (F072(x) + 1)
#define F074(x) (F073(x) + 1)
#define F075(x) (F074(x) + 1)
#define F076(x) (F075(x) + 1)
#define F077(x) (F076(x) + 1)
#define F078(x) (F077(x) + 1)
#define F079(x) (F078(x) + 1)
#define F080(x) (F079(x) + 1)
#define F081(x) (F080(x) + 1)
#define F082(x) (F081(x) + 1)
#define F083(x) (F082(x) + 1)
#define F084(x) (F083(x) + 1)
#define F085(x) (F084(x) + 1)
#define F086(x) (F085(x) + 1)
#define F087(x) (F086(x) + 1)
#define F088(x) (F087(x) + 1)
#define F089(x) (F088(x) + 1)
#define F090(x) (F089(x) + 1)
#define F091(x) (F090(x) + 1)
#define F092(x) (F091(x) + 1)
#define F093(x) (F092(x) + 1)
#define F094(x) (F093(x) + 1)
#define F095(x) (F094(x) + 1)
#define F096(x) (F095(x) + 1)
#define F097(x) (F096(x) + 1)
#define F098(x) (F097(x) + 1)
#define F099(x) (F098(x) + 1)
#define F100(x) (F099(x) + 1)

// 4. Object-like with ## in each body, 100 levels: 1 ## 0 - 9 adds one.
#define K000 0
#define K001 K000 + 1 ## 0 - 9
#define K002 K001 + 1 ## 0 - 9
#define K003 K002 + 1 ## 0 - 9
#define K004 K003 + 1 ## 0 - 9
#define K005 K004 + 1 ## 0 - 9
#define K006 K005 + 1 ## 0 - 9
#define K007 K006 + 1 ## 0 - 9
#define K008 K007 + 1 ## 0 - 9
#define K009 K008 + 1 ## 0 - 9
#define K010 K009 + 1 ## 0 - 9
#define K011 K010 + 1 ## 0 - 9
#define K012 K011 + 1 ## 0 - 9
#define K013 K012 + 1 ## 0 - 9
#define K014 K013 + 1 ## 0 - 9
#define K015 K014 + 1 ## 0 - 9
#define K016 K015 + 1 ## 0 - 9
#define K017 K016 + 1 ## 0 - 9
#define K018 K017 + 1 ## 0 - 9
#define K019 K018 + 1 ## 0 - 9
#define K020 K019 + 1 ## 0 - 9
#define K021 K020 + 1 ## 0 - 9
#define K022 K021 + 1 ## 0 - 9
#define K023 K022 + 1 ## 0 - 9
#define K024 K023 + 1 ## 0 - 9
#define K025 K024 + 1 ## 0 - 9
#define K026 K025 + 1 ## 0 - 9
#define K027 K026 + 1 ## 0 - 9
#define K028 K027 + 1 ## 0 - 9
#define K029 K028 + 1 ## 0 - 9
#define K030 K029 + 1 ## 0 - 9
#define K031 K030 + 1 ## 0 - 9
#define K032 K031 + 1 ## 0 - 9
#define K033 K032 + 1 ## 0 - 9
#define K034 K033 + 1 ## 0 - 9
#define K035 K034 + 1 ## 0 - 9
#define K036 K035 + 1 ## 0 - 9
#define K037 K036 + 1 ## 0 - 9
#define K038 K037 + 1 ## 0 - 9
#define K039 K038 + 1 ## 0 - 9
#define K040 K039 + 1 ## 0 - 9
#define K041 K040 + 1 ## 0 - 9
#define K042 K041 + 1 ## 0 - 9
#define K043 K042 + 1 ## 0 - 9
#define K044 K043 + 1 ## 0 - 9
#define K045 K044 + 1 ## 0 - 9
#define K046 K045 + 1 ## 0 - 9
#define K047 K046 + 1 ## 0 - 9
#define K048 K047 + 1 ## 0 - 9
#define K049 K048 + 1 ## 0 - 9
#define K050 K049 + 1 ## 0 - 9
#define K051 K050 + 1 ## 0 - 9
#define K052 K051 + 1 ## 0 - 9
#define K053 K052 + 1 ## 0 - 9
#define K054 K053 + 1 ## 0 - 9
#define K055 K054 + 1 ## 0 - 9
#define K056 K055 + 1 ## 0 - 9
#define K057 K056 + 1 ## 0 - 9
#define K058 K057 + 1 ## 0 - 9
#define K059 K058 + 1 ## 0 - 9
#define K060 K059 + 1 ## 0 - 9
#define K061 K060 + 1 ## 0 - 9
#define K062 K061 + 1 ## 0 - 9
#define K063 K062 + 1 ## 0 - 9
#define K064 K063 + 1 ## 0 - 9
#define K065 K064 + 1 ## 0 - 9
#define K066 K065 + 1 ## 0 - 9
#define K067 K066 + 1 ## 0 - 9
#define K068 K067 + 1 ## 0 - 9
#define K069 K068 + 1 ## 0 - 9
#define K070 K069 + 1 ## 0 - 9
#define K071 K070 + 1 ## 0 - 9
#define K072 K071 + 1 ## 0 - 9
#define K073 K072 + 1 ## 0 - 9
#define K074 K073 + 1 ## 0 - 9
#define K075 K074 + 1 ## 0 - 9
#define K076 K075 + 1 ## 0 - 9
#define K077 K076 + 1 ## 0 - 9
#define K078 K077 + 1 ## 0 - 9
#define K079 K078 + 1 ## 0 - 9
#define K080 K079 + 1 ## 0 - 9
#define K081 K080 + 1 ## 0 - 9
#define K082 K081 + 1 ## 0 - 9
#define K083 K082 + 1 ## 0 - 9
#define K084 K083 + 1 ## 0 - 9
#define K085 K084 + 1 ## 0 - 9
#define K086 K085 + 1 ## 0 - 9
#define K087 K086 + 1 ## 0 - 9
#define K088 K087 + 1 ## 0 - 9
#define K089 K088 + 1 ## 0 - 9
#define K090 K089 + 1 ## 0 - 9
#define K091 K090 + 1 ## 0 - 9
#define K092 K091 + 1 ## 0 - 9
#define K093 K092 + 1 ## 0 - 9
#define K094 K093 + 1 ## 0 - 9
#define K095 K094 + 1 ## 0 - 9
#define K096 K095 + 1 ## 0 - 9
#define K097 K096 + 1 ## 0 - 9
#define K098 K097 + 1 ## 0 - 9
#define K099 K098 + 1 ## 0 - 9
#define K100 K099 + 1 ## 0 - 9

// 5. A function name reached through 100 object-like levels inside an argument: its hide set and the frame's
// share no node, so the union and the intersection build new ones.
#define HC_TWICE(x) ((x) * 2)
#define N000 HC_TWICE
#define N001 N000
#define N002 N001
#define N003 N002
#define N004 N003
#define N005 N004
#define N006 N005
#define N007 N006
#define N008 N007
#define N009 N008
#define N010 N009
#define N011 N010
#define N012 N011
#define N013 N012
#define N014 N013
#define N015 N014
#define N016 N015
#define N017 N016
#define N018 N017
#define N019 N018
#define N020 N019
#define N021 N020
#define N022 N021
#define N023 N022
#define N024 N023
#define N025 N024
#define N026 N025
#define N027 N026
#define N028 N027
#define N029 N028
#define N030 N029
#define N031 N030
#define N032 N031
#define N033 N032
#define N034 N033
#define N035 N034
#define N036 N035
#define N037 N036
#define N038 N037
#define N039 N038
#define N040 N039
#define N041 N040
#define N042 N041
#define N043 N042
#define N044 N043
#define N045 N044
#define N046 N045
#define N047 N046
#define N048 N047
#define N049 N048
#define N050 N049
#define N051 N050
#define N052 N051
#define N053 N052
#define N054 N053
#define N055 N054
#define N056 N055
#define N057 N056
#define N058 N057
#define N059 N058
#define N060 N059
#define N061 N060
#define N062 N061
#define N063 N062
#define N064 N063
#define N065 N064
#define N066 N065
#define N067 N066
#define N068 N067
#define N069 N068
#define N070 N069
#define N071 N070
#define N072 N071
#define N073 N072
#define N074 N073
#define N075 N074
#define N076 N075
#define N077 N076
#define N078 N077
#define N079 N078
#define N080 N079
#define N081 N080
#define N082 N081
#define N083 N082
#define N084 N083
#define N085 N084
#define N086 N085
#define N087 N086
#define N088 N087
#define N089 N088
#define N090 N089
#define N091 N090
#define N092 N091
#define N093 N092
#define N094 N093
#define N095 N094
#define N096 N095
#define N097 N096
#define N098 N097
#define N099 N098
#define N100 N099
#define HC_APPLY(f, v) f(v)
#define HC_ID(x) x
#define HC_ID2(x) HC_ID(x)

// 6. #if over the 300-level chain: R300 is left an identifier, 0 there.
#if R300 == 300
#define HC_IF 1
#else
#define HC_IF 0
#endif

int hide_chain_values(int* out)
{
    int n = 0;
    out[n++] = R300;                    // 307
    out[n++] = R150;                    // 301
    out[n++] = G300(1);                 // 302
    out[n++] = G064(5);                 // 308
    out[n++] = F100(1);                 // 101
    out[n++] = K100;                    // 100
    out[n++] = HC_APPLY(N100, 3);       // 6
    out[n++] = HC_ID2(R300);            // 307
    out[n++] = HC_ID2(HC_APPLY(N064, G300(2))); // 608
    out[n++] = HC_ID2(F100(1));         // 101
    out[n++] = HC_ID2(G300(1));         // 302
    out[n++] = HC_IF;                   // 1

    // 7. The chain ends in a call now, whose name and parenthesis come from two macros. Each has a hide set of its own with over 300 macros. The
    // call gets what is in both, which is all of the chain, so the names in it stay identifiers.
#undef HC_END
#define HC_END HC_ID(HC_NAME HC_PAREN)
#define HC_NAME HC_F
#define HC_PAREN (1)
#define HC_F(x) (x + R237 * 3 + R238 * 5 + R239 * 7 + R240 * 9 + R241 * 11 + R242 * 13 + R243 * 15 + R244 * 17 \
    + R245 * 19 + R246 * 21 + R247 * 23 + R248 * 25 + R249 * 27 + R250 * 29 + R251 * 31 + R252 * 33 + R253 * 35 \
    + R254 * 37 + R255 * 39 + R256 * 41 + R257 * 43 + R258 * 45 + R259 * 47 + R260 * 49 + R261 * 51 + R262 * 53)
    out[n++] = R300;                    // 13054
    return n;
}
