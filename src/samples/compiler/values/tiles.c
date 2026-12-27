// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Literals of several pieces at every column (#4961): the values suite compiles this at every tile target from 16 to 80,
// so that lexing rounds end inside them, and compares each object with the default target's. The lone integers
// before '/' at the end once made a round with one slot left give its only token back forever (#5312).

double v0(double x) {return x * 1.5e-3f + .5e-2f; }
double v1(double x) {return x * 0x1p-120f + 3.e+2f; }
double v2(double x) { return x * 0x1.8p-3f - 1.e-3; }
double v3(double x) { return x * 2.5E+7 - 0x.8p1; }
double v4(double x) {  return x * 12e-3f + 6e+1; }
double v5(double x) {  return x * 1.25e-10 + 7.5e-1; }
double v6(double x) {   return x * 0x1p-120f + 3.e+2f; }
double v7(double x) {   return x * 1e-3f - 0x1.0p-1074; }
double v8(double x) {    return x * 2.5E+7 - 0x.8p1; }
double v9(double x) {    return x * 1.5e-3f + .5e-2f; }
double v10(double x) {     return x * 1.25e-10 + 7.5e-1; }
double v11(double x) {     return x * 0x1.8p-3f - 1.e-3; }
double v12(double x) {      return x * 1e-3f - 0x1.0p-1074; }
double v13(double x) {      return x * 12e-3f + 6e+1; }
double v14(double x) {       return x * 1.5e-3f + .5e-2f; }
double v15(double x) {       return x * 0x1p-120f + 3.e+2f; }
double v16(double x) {        return x * 0x1.8p-3f - 1.e-3; }
double v17(double x) {        return x * 2.5E+7 - 0x.8p1; }
double v18(double x) {         return x * 12e-3f + 6e+1; }
double v19(double x) {         return x * 1.25e-10 + 7.5e-1; }
double v20(double x) {          return x * 0x1p-120f + 3.e+2f; }
double v21(double x) {          return x * 1e-3f - 0x1.0p-1074; }
double v22(double x) {           return x * 2.5E+7 - 0x.8p1; }
double v23(double x) {           return x * 1.5e-3f + .5e-2f; }
double v24(double x) {            return x * 1.25e-10 + 7.5e-1; }
double v25(double x) {            return x * 0x1.8p-3f - 1.e-3; }
double v26(double x) {             return x * 1e-3f - 0x1.0p-1074; }
double v27(double x) {             return x * 12e-3f + 6e+1; }
double v28(double x) {              return x * 1.5e-3f + .5e-2f; }
double v29(double x) {              return x * 0x1p-120f + 3.e+2f; }
double v30(double x) {               return x * 0x1.8p-3f - 1.e-3; }
double v31(double x) {               return x * 2.5E+7 - 0x.8p1; }
double v32(double x) {                return x * 12e-3f + 6e+1; }
double v33(double x) {                return x * 1.25e-10 + 7.5e-1; }
double v34(double x) {                 return x * 0x1p-120f + 3.e+2f; }
double v35(double x) {                 return x * 1e-3f - 0x1.0p-1074; }
double v36(double x) {                  return x * 2.5E+7 - 0x.8p1; }
double v37(double x) {                  return x * 1.5e-3f + .5e-2f; }
double v38(double x) {                   return x * 1.25e-10 + 7.5e-1; }
double v39(double x) {                   return x * 0x1.8p-3f - 1.e-3; }
double v40(double x) {                    return x * 1e-3f - 0x1.0p-1074; }
double v41(double x) {                    return x * 12e-3f + 6e+1; }
double v42(double x) {                     return x * 1.5e-3f + .5e-2f; }
double v43(double x) {                     return x * 0x1p-120f + 3.e+2f; }
double v44(double x) {                      return x * 0x1.8p-3f - 1.e-3; }
double v45(double x) {                      return x * 2.5E+7 - 0x.8p1; }
double v46(double x) {                       return x * 12e-3f + 6e+1; }
double v47(double x) {                       return x * 1.25e-10 + 7.5e-1; }
double v48(double x) {                        return x * 0x1p-120f + 3.e+2f; }
double v49(double x) {                        return x * 1e-3f - 0x1.0p-1074; }
double v50(double x) {                         return x * 2.5E+7 - 0x.8p1; }
double v51(double x) {                         return x * 1.5e-3f + .5e-2f; }
double v52(double x) {                          return x * 1.25e-10 + 7.5e-1; }
double v53(double x) {                          return x * 0x1.8p-3f - 1.e-3; }
double v54(double x) {                           return x * 1e-3f - 0x1.0p-1074; }
double v55(double x) {                           return x * 12e-3f + 6e+1; }
double v56(double x) {                            return x * 1.5e-3f + .5e-2f; }
double v57(double x) {                            return x * 0x1p-120f + 3.e+2f; }
double v58(double x) {                             return x * 0x1.8p-3f - 1.e-3; }
double v59(double x) {                             return x * 2.5E+7 - 0x.8p1; }
double v60(double x) {                              return x * 12e-3f + 6e+1; }
double v61(double x) {                              return x * 1.25e-10 + 7.5e-1; }
double v62(double x) {                               return x * 0x1p-120f + 3.e+2f; }
double v63(double x) {                               return x * 1e-3f - 0x1.0p-1074; }
double v64(double x) {                                return x * 2.5E+7 - 0x.8p1; }
double v65(double x) {                                return x * 1.5e-3f + .5e-2f; }
double v66(double x) {                                 return x * 1.25e-10 + 7.5e-1; }
double v67(double x) {                                 return x * 0x1.8p-3f - 1.e-3; }
double v68(double x) {                                  return x * 1e-3f - 0x1.0p-1074; }
double v69(double x) {                                  return x * 12e-3f + 6e+1; }
double v70(double x) {                                   return x * 1.5e-3f + .5e-2f; }
double v71(double x) {                                   return x * 0x1p-120f + 3.e+2f; }
double v72(double x) {                                    return x * 0x1.8p-3f - 1.e-3; }
double v73(double x) {                                    return x * 2.5E+7 - 0x.8p1; }
double v74(double x) {                                     return x * 12e-3f + 6e+1; }
double v75(double x) {                                     return x * 1.25e-10 + 7.5e-1; }
double v76(double x) {                                      return x * 0x1p-120f + 3.e+2f; }
double v77(double x) {                                      return x * 1e-3f - 0x1.0p-1074; }
double v78(double x) {                                       return x * 2.5E+7 - 0x.8p1; }
double v79(double x) {                                       return x * 1.5e-3f + .5e-2f; }
double v80(double x) {                                        return x * 1.25e-10 + 7.5e-1; }
double v81(double x) {                                        return x * 0x1.8p-3f - 1.e-3; }
double v82(double x) {                                         return x * 1e-3f - 0x1.0p-1074; }
double v83(double x) {                                         return x * 12e-3f + 6e+1; }
double v84(double x) {                                          return x * 1.5e-3f + .5e-2f; }
double v85(double x) {                                          return x * 0x1p-120f + 3.e+2f; }
double v86(double x) {                                           return x * 0x1.8p-3f - 1.e-3; }
double v87(double x) {                                           return x * 2.5E+7 - 0x.8p1; }
double v88(double x) {                                            return x * 12e-3f + 6e+1; }
double v89(double x) {                                            return x * 1.25e-10 + 7.5e-1; }
double v90(double x) {                                             return x * 0x1p-120f + 3.e+2f; }
double v91(double x) {                                             return x * 1e-3f - 0x1.0p-1074; }
double v92(double x) {                                              return x * 2.5E+7 - 0x.8p1; }
double v93(double x) {                                              return x * 1.5e-3f + .5e-2f; }
double v94(double x) {                                               return x * 1.25e-10 + 7.5e-1; }
double v95(double x) {                                               return x * 0x1.8p-3f - 1.e-3; }
double v96(double x) {                                                return x * 1e-3f - 0x1.0p-1074; }
double v97(double x) {                                                return x * 12e-3f + 6e+1; }
double v98(double x) {                                                 return x * 1.5e-3f + .5e-2f; }
double v99(double x) {                                                 return x * 0x1p-120f + 3.e+2f; }
double v100(double x) {                                                  return x * 0x1.8p-3f - 1.e-3; }
double v101(double x) {                                                  return x * 2.5E+7 - 0x.8p1; }
double v102(double x) {                                                   return x * 12e-3f + 6e+1; }
double v103(double x) {                                                   return x * 1.25e-10 + 7.5e-1; }
double v104(double x) {                                                    return x * 0x1p-120f + 3.e+2f; }
double v105(double x) {                                                    return x * 1e-3f - 0x1.0p-1074; }
double v106(double x) {                                                     return x * 2.5E+7 - 0x.8p1; }
double v107(double x) {                                                     return x * 1.5e-3f + .5e-2f; }
double v108(double x) {                                                      return x * 1.25e-10 + 7.5e-1; }
double v109(double x) {                                                      return x * 0x1.8p-3f - 1.e-3; }
double v110(double x) {                                                       return x * 1e-3f - 0x1.0p-1074; }
double v111(double x) {                                                       return x * 12e-3f + 6e+1; }
double v112(double x) {                                                        return x * 1.5e-3f + .5e-2f; }
double v113(double x) {                                                        return x * 0x1p-120f + 3.e+2f; }
double v114(double x) {                                                         return x * 0x1.8p-3f - 1.e-3; }
double v115(double x) {                                                         return x * 2.5E+7 - 0x.8p1; }
double v116(double x) {                                                          return x * 12e-3f + 6e+1; }
double v117(double x) {                                                          return x * 1.25e-10 + 7.5e-1; }
double v118(double x) {                                                           return x * 0x1p-120f + 3.e+2f; }
double v119(double x) {                                                           return x * 1e-3f - 0x1.0p-1074; }
double v120(double x) {                                                            return x * 2.5E+7 - 0x.8p1; }
double v121(double x) {                                                            return x * 1.5e-3f + .5e-2f; }
double v122(double x) {                                                             return x * 1.25e-10 + 7.5e-1; }
double v123(double x) {                                                             return x * 0x1.8p-3f - 1.e-3; }
double v124(double x) {                                                              return x * 1e-3f - 0x1.0p-1074; }
double v125(double x) {                                                              return x * 12e-3f + 6e+1; }
double v126(double x) {                                                               return x * 1.5e-3f + .5e-2f; }
double v127(double x) {                                                               return x * 0x1p-120f + 3.e+2f; }

int lone0 = 7 / 1;
int lone1 = 7 / 1;
int lone2 = 7 / 1;
int lone3 = 7 / 1;
int lone4 = 7 / 1;
int lone5 = 7 / 1;
int lone6 = 7 / 1;
int lone7 = 7 / 1;
int lone8 = 7 / 1;
int lone9 = 7 / 1;
int lone10 = 7 / 1;
int lone11 = 7 / 1;
int lone12 = 7 / 1;
int lone13 = 7 / 1;
int lone14 = 7 / 1;
int lone15 = 7 / 1;
int lone16 = 7 / 1;
int lone17 = 7 / 1;
int lone18 = 7 / 1;
int lone19 = 7 / 1;
int lone20 = 7 / 1;
int lone21 = 7 / 1;
int lone22 = 7 / 1;
int lone23 = 7 / 1;
int lone24 = 7 / 1;
int lone25 = 7 / 1;
int lone26 = 7 / 1;
int lone27 = 7 / 1;
int lone28 = 7 / 1;
int lone29 = 7 / 1;
int lone30 = 7 / 1;
int lone31 = 7 / 1;
int lone32 = 7 / 1;
int lone33 = 7 / 1;
int lone34 = 7 / 1;
int lone35 = 7 / 1;
int lone36 = 7 / 1;
int lone37 = 7 / 1;
int lone38 = 7 / 1;
int lone39 = 7 / 1;
int lone40 = 7 / 1;
int lone41 = 7 / 1;
int lone42 = 7 / 1;
int lone43 = 7 / 1;
int lone44 = 7 / 1;
int lone45 = 7 / 1;
int lone46 = 7 / 1;
int lone47 = 7 / 1;
int lone48 = 7 / 1;
int lone49 = 7 / 1;
int lone50 = 7 / 1;
int lone51 = 7 / 1;
int lone52 = 7 / 1;
int lone53 = 7 / 1;
int lone54 = 7 / 1;
int lone55 = 7 / 1;
int lone56 = 7 / 1;
int lone57 = 7 / 1;
int lone58 = 7 / 1;
int lone59 = 7 / 1;
int lone60 = 7 / 1;
int lone61 = 7 / 1;
int lone62 = 7 / 1;
int lone63 = 7 / 1;
int lone_sum(void) { return lone0 + lone31 + lone63; }
