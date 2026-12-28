/* patch_calendar.js — Lane B (intl402/Temporal): non-ISO calendars.
 *
 * Native mbjs Temporal/Intl only know iso8601/gregory. This boot-prelude
 * overlay adds the Intl Era-monthcode calendar set on top of the native
 * objects: a native Temporal instance still carries the ISO date, a WeakMap
 * side table carries its calendar id, and prototype getters/methods are
 * replaced with calendar-aware versions that delegate to the saved native
 * implementations for iso8601. Intl.DateTimeFormat gets the same treatment
 * (constructor wrapper + format/formatToParts/resolvedOptions interception),
 * plus Intl.supportedValuesOf('calendar'), Intl.Locale.getCalendars and
 * Temporal.Now.plainDate/plainDateTime/zonedDateTime.
 *
 * Calendar math is self-contained (no ICU):
 *  - arithmetic, exact for all years: gregory, buddhist, roc, japanese
 *    (era table), coptic, ethiopic, ethioaa, indian, persian (33-year
 *    cycle), islamic-civil, islamic-tbla, hebrew (molad/postponement).
 *    Cross-checked against ICU (Node 24) sample dates 1800-2200: exact.
 *  - table-driven: chinese/dangi years 1800-2200 and islamic-umalqura
 *    years 1300-1600 AH (month-length tables derived from ICU data).
 *    Outside those ranges chinese/dangi extrapolate the 19-year cycle and
 *    umalqura falls back to tabular islamic-civil — honest limits, dates
 *    there can differ from ICU by days/months.
 *  - DTF-only ids: "islamic" resolves to islamic-tbla (spec fallback),
 *    "islamic-rgsa" is ignored (locale default), per Intl Era-monthcode.
 * Month/era names are en-only; other locales reuse en names with the
 * native formatter's pattern/numbering where possible.
 */
(function () {
    'use strict';
    if (typeof Temporal === 'undefined' || typeof Intl === 'undefined') return;
    if (globalThis.__mbjs_calendar_patch) return;
    globalThis.__mbjs_calendar_patch = true;

    var floorDiv = function (a, b) { return Math.floor(a / b); };
    var mod = function (a, b) { return a - Math.floor(a / b) * b; };
    var clamp = function (v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); };

    /* ---- ISO civil <-> epoch days (Howard Hinnant algorithms) ---- */
    function isoToDays(y, m, d) {
        var yy = m <= 2 ? y - 1 : y;
        var era = floorDiv(yy, 400);
        var yoe = yy - era * 400;
        var mp = m > 2 ? m - 3 : m + 9;
        var doy = floorDiv(153 * mp + 2, 5) + d - 1;
        var doe = yoe * 365 + floorDiv(yoe, 4) - floorDiv(yoe, 100) + doy;
        return era * 146097 + doe - 719468;
    }
    function daysToIso(z) {
        var zz = z + 719468;
        var era = floorDiv(zz, 146097);
        var doe = zz - era * 146097;
        var yoe = floorDiv(doe - floorDiv(doe, 1460) + floorDiv(doe, 36524) - floorDiv(doe, 146096), 365);
        var y = yoe + era * 400;
        var doy = doe - (365 * yoe + floorDiv(yoe, 4) - floorDiv(yoe, 100));
        var mp = floorDiv(5 * doy + 2, 153);
        var d = doy - floorDiv(153 * mp + 2, 5) + 1;
        var m = mp < 10 ? mp + 3 : mp - 9;
        return { year: m <= 2 ? y + 1 : y, month: m, day: d };
    }
    function isoLeap(y) { return mod(y, 4) === 0 && (mod(y, 100) !== 0 || mod(y, 400) === 0); }
    var ISO_MLEN = [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31];
    function isoMonthLen(y, m) { return m === 2 && isoLeap(y) ? 29 : ISO_MLEN[m - 1]; }
    function pad2(n) { return (n < 10 ? '0' : '') + n; }
    function monthCodeOf(n, leap) { return 'M' + pad2(n) + (leap ? 'L' : ''); }
    function parseMonthCode(s) {
        if (typeof s !== 'string') throw new TypeError('monthCode must be a string');
        if (s.length < 3 || s.length > 4 || s.charAt(0) !== 'M' ||
            s.charAt(1) < '0' || s.charAt(1) > '9' ||
            s.charAt(2) < '0' || s.charAt(2) > '9' ||
            (s.length === 4 && s.charAt(3) !== 'L'))
            throw new RangeError('invalid monthCode: ' + s);
        var n = parseInt(s.slice(1, 3), 10);
        var m = [s, s.slice(1, 3), s.length === 4 ? 'L' : undefined];
        if (n < 1 || n > 13) throw new RangeError('invalid monthCode: ' + s);
        return { num: n, leap: !!m[2], code: s };
    }

    /* ---- tables: chinese/dangi 1800-2200, umalqura 1300-1600 ----
       lunisolar entry: cnyOffsetFromIsoJan1,leapMonthCodeNum,monthLenMask
       (bit i set = ordinal month i+1 has 30 days, else 29) */
    var CHINESE_TABLE = '24,5,2733;43,0,2774;33,0,1492;22,2,3497;41,0,3749;30,7,3722;48,0,1675;37,0,1319;26,5,2391;44,0,2395;34,0,2778;24,3,5844;43,0,1876;31,11,5957;50,0,2885;39,0,2699;28,6,5419;46,0,1197;35,0,2413;25,4,2922;44,0,2986;33,0,2964;22,3,6981;41,0,3397;30,7,6805;48,0,2709;37,0,1325;26,6,2733;45,0,2741;34,0,3498;24,4,7588;43,0,3746;32,9,7498;50,0,3402;39,0,2710;28,6,5430;47,0,1370;35,0,2773;25,4,5834;44,0,1874;33,0,3749;22,3,5450;40,0,1355;29,7,2711;48,0,2731;37,0,1370;26,5,2901;45,0,2985;35,0,1874;23,4,6821;42,0,2853;31,8,6731;50,0,2381;38,0,2733;28,7,5482;47,0,1460;36,0,2985;25,5,7506;44,0,3474;33,0,3365;22,3,6733;40,0,2390;29,8,4789;48,0,2774;38,0,1748;26,5,3497;45,0,3785;35,0,3730;24,4,3366;41,0,1319;30,10,2647;49,0,2395;39,0,2906;28,6,5844;47,0,1876;36,0,1865;25,5,5779;43,0,2707;32,0,1323;21,3,2651;40,0,2413;29,7,2922;48,0,3498;38,0,2980;27,5,6985;45,0,3401;34,0,2709;23,4,5419;42,0,1325;30,12,2733;49,0,2741;39,0,3498;29,6,7588;47,0,3748;36,0,3402;25,5,6805;44,0,2710;32,0,1334;21,3,2741;40,0,2773;30,8,5842;49,0,1874;38,0,3749;28,5,5706;46,0,1611;34,0,2715;24,4,5462;43,0,1386;32,0,2905;21,2,5970;40,0,1874;29,6,6949;48,0,2853;36,0,2635;25,5,5291;44,0,685;33,0,1387;22,3,2921;41,0,3497;31,7,7570;50,0,3730;38,0,3365;27,6,6733;46,0,2646;35,0,694;23,4,5557;43,0,1748;32,0,3753;22,2,7826;40,0,3730;29,6,3366;47,0,1323;36,0,2647;25,5,4790;44,0,2906;34,0,1748;23,3,3785;41,0,1865;30,7,5779;49,0,2707;38,0,1323;26,6,2651;45,0,2733;35,0,1386;24,4,6997;43,0,2980;32,0,2889;21,2,6803;40,0,2709;28,7,5421;47,0,1334;36,0,2733;26,5,5546;44,0,3506;34,0,3492;23,3,7497;42,0,3402;30,8,2709;48,0,2711;38,0,1366;27,6,2741;45,0,2773;35,0,1746;24,4,3749;43,0,3749;32,0,1610;20,3,3223;39,0,2715;29,7,5466;47,0,1386;36,0,2921;26,5,5970;45,0,2898;33,0,2853;22,4,5707;41,0,2635;30,8,5291;48,0,685;37,0,1389;27,6,2921;46,0,3497;35,0,3474;24,4,7461;43,0,3365;32,10,6733;50,0,2646;39,0,694;28,6,5549;47,0,1749;36,0,3753;26,5,7826;45,0,3730;34,0,3366;22,3,2646;40,0,2647;30,8,5334;49,0,858;37,0,1749;27,5,3785;46,0,1865;35,0,1683;23,4,5419;42,0,1323;31,0,2651;21,2,5466;39,0,1386;28,7,6997;48,0,2980;37,0,2889;25,5,6803;44,0,2709;33,0,1325;22,4,2669;40,0,2741;30,9,5546;49,0,1490;38,0,3493;27,6,7498;46,0,3658;35,0,3221;24,4,5422;42,0,1366;31,0,2741;21,2,5554;40,0,1746;28,6,3749;47,0,1829;36,0,3658;25,5,3223;43,0,3243;33,0,347;22,3,2774;41,0,2921;30,11,5970;49,0,2898;38,0,2853;27,6,6731;45,0,2635;34,0,1195;23,5,1371;42,0,1453;31,0,2922;21,2,6994;40,0,3474;29,7,7461;47,0,3365;36,0,2645;25,5,5293;44,0,1206;32,0,1461;22,3,3498;41,0,3785;31,8,7826;49,0,3730;38,0,3366;27,6,2646;45,0,2647;34,0,1238;23,4,1749;42,0,1877;32,0,1865;20,3,3731;39,0,1683;28,7,5419;47,0,1323;35,0,2651;25,5,5466;44,0,1386;33,0,2917;22,4,5962;41,0,2889;30,8,6805;49,0,2709;37,0,1325;26,6,2733;45,0,2741;35,0,1450;23,4,2981;42,0,3493;32,0,3402;21,3,7317;39,0,3222;28,7,6478;47,0,1366;36,0,2741;25,5,5554;44,0,1746;33,0,3749;23,4,3658;40,0,1675;29,8,3223;48,0,1195;37,0,1371;26,6,2774;45,0,2922;35,0,1874;24,4,5925;42,0,2885;31,0,2699;20,2,5275;39,0,1195;28,7,2411;47,0,1453;37,0,2986;27,5,6994;45,0,3474;34,0,3365;23,4,6731;42,0,2645;30,9,5293;49,0,1206;38,0,1717;28,6,3498;46,0,3785;36,0,3730;25,4,7461;44,0,3370;32,0,2646;21,3,5302;40,0,1370;29,7,2773;47,0,1877;37,0,1866;26,5,3731;45,0,1685;33,0,1323;22,4,2647;41,0,2715;31,11,5466;49,0,1386;38,0,2917;28,6,5962;47,0,2890;35,0,2837;24,5,5419;43,0,1357;32,0,2733;21,2,5482;40,0,1450;29,7,2981;48,0,3493;37,0,3402;26,5,7445;45,0,3350;34,0,2382;22,4,2733;41,0,2774;31,0,1460;20,1,3493;38,0,3749;28,6,3722;46,0,1675;35,0,3351;24,5,2390;42,0,2395;32,0,2778;22,3,5844;40,0,1876;29,7,5957;48,0,2885;37,0,2699;25,6,5419;44,0,1197;33,0,2411;23,4,2922;41,0,2986;31,10,6996;50,0,3490;39,0,3397;27,6,6805;46,0,2709;35,0,1325;24,4,2477;42,0,1717;32,0,3498;22,3,7588;41,0,3746;29,7,7494;48,0,3402;37,0,2710;26,6,5430;44,0,1370;33,0,2773;23,4,5834;42,0,1874;30,0,3749;20,2,3402;38,0,1355;27,6,2711;45,0,2731;35,0,1370;24,5,2773;43,0,2921;32,0,1874;21,3,6821;40,0,2853;29,7,6731;47,0,2381;36,0,2733;26,5,5482;45,0,1460';
    var DANGI_TABLE = '24,5,2733;43,0,2774;33,0,1492;22,2,3497;41,0,3749;30,7,3722;48,0,1675;37,0,1319;26,5,2391;44,0,2395;34,0,2778;24,3,5844;43,0,1876;31,11,5957;50,0,2885;39,0,2699;28,6,5419;46,0,1197;35,0,2413;25,4,2922;44,0,2986;33,0,2964;22,3,6981;41,0,3397;30,7,6805;48,0,2709;37,0,1325;26,6,2733;45,0,2741;34,0,3498;24,4,7588;43,0,3746;32,9,7498;50,0,3402;39,0,2710;28,6,5430;47,0,1370;35,0,2773;25,4,5834;44,0,1874;33,0,3749;22,3,5450;40,0,1355;29,7,2711;48,0,2731;37,0,1370;26,5,2901;45,0,2985;35,0,1874;23,4,6821;42,0,2853;31,8,6731;50,0,2381;38,0,2733;28,7,5482;47,0,1460;36,0,2985;25,5,7506;44,0,3474;33,0,3365;22,3,6733;40,0,2390;29,8,4789;48,0,2774;38,0,1748;26,5,3497;45,0,3785;35,0,3730;24,4,3366;41,0,1319;30,10,2647;49,0,2395;39,0,2906;28,6,5844;47,0,1876;36,0,1865;25,5,5779;43,0,2707;32,0,1323;21,3,2651;40,0,2413;29,7,2922;48,0,3498;38,0,2980;27,5,6985;45,0,3401;34,0,2709;23,4,5419;42,0,1325;30,12,2733;49,0,2741;39,0,3498;29,6,7588;47,0,3748;36,0,3402;25,5,6805;44,0,2710;32,0,1366;21,3,2741;40,0,2773;30,8,5842;49,0,1874;38,0,3749;28,5,5706;46,0,1611;34,0,2715;24,4,5462;43,0,1386;32,0,2905;21,2,5970;40,0,1874;29,6,6949;48,0,2853;36,0,2635;25,5,4763;44,0,2733;34,0,1386;22,2,2921;41,0,2985;31,7,6994;50,0,3474;38,0,3365;27,5,6733;46,0,2390;35,0,693;23,4,5549;43,0,1748;32,0,3497;22,2,7570;40,0,3730;29,6,3366;47,0,1319;36,0,2647;25,5,4790;44,0,2778;34,0,1748;23,3,3753;41,0,1865;30,7,5779;49,0,2707;38,0,1323;26,6,2651;45,0,2413;35,0,2922;25,4,6996;43,0,2980;32,0,2889;21,2,6803;40,0,2709;28,7,5419;47,0,1325;36,0,2733;26,5,5482;44,0,3506;34,0,3492;23,3,7497;42,0,3402;30,8,6805;49,0,2710;38,0,1366;27,6,2741;45,0,2773;35,0,1746;24,4,3749;43,0,3749;32,0,3658;21,3,3222;39,0,2715;29,7,5462;47,0,1386;36,0,2905;26,5,5970;45,0,1874;33,0,1829;22,4,5707;41,0,2635;30,8,4779;48,0,685;37,0,1387;27,6,2921;46,0,3497;35,0,3474;24,4,6949;43,0,3365;32,10,6733;50,0,2646;39,0,694;28,6,5549;48,0,1748;36,0,3497;26,5,7570;45,0,3730;34,0,3366;22,3,2646;40,0,2647;30,8,4790;49,0,2906;38,0,1748;27,5,3785;46,0,1865;35,0,1683;23,4,5415;42,0,1323;31,0,2651;21,2,5466;39,0,874;28,7,6997;48,0,2980;37,0,2889;25,5,6803;44,0,2709;33,0,1325;22,3,2653;40,0,2733;30,9,5546;49,0,1490;38,0,3493;27,5,7497;46,0,3402;35,0,2709;24,4,5421;42,0,1366;31,0,2741;21,2,5546;40,0,1746;28,6,3749;47,0,3749;37,0,3658;26,5,3222;43,0,3227;33,0,1370;22,3,2773;41,0,2921;30,11,5970;49,0,1874;38,0,2853;27,6,5707;45,0,2635;34,0,1195;23,5,1371;42,0,1389;31,0,2921;21,2,6994;40,0,3474;29,7,7461;47,0,3365;36,0,2637;25,5,5293;44,0,694;32,0,1461;22,3,3497;41,0,3529;31,8,7570;49,0,3730;38,0,3366;27,6,2646;45,0,2647;34,0,1238;23,4,1717;42,0,1749;32,0,3785;21,3,3730;39,0,1683;28,7,5419;47,0,1323;35,0,2651;25,5,5466;44,0,1386;33,0,2901;22,4,5961;41,0,2889;30,8,6803;49,0,2709;37,0,1325;26,6,2733;45,0,2741;35,0,1450;23,4,2981;42,0,3493;32,0,3402;21,3,6805;39,0,3221;28,7,5422;47,0,1366;36,0,2741;25,5,5554;44,0,1746;33,0,3749;23,4,7754;41,0,1610;29,8,3223;48,0,3243;38,0,1370;26,6,2773;45,0,2921;35,0,1874;24,4,3749;42,0,2853;31,0,1611;20,3,5271;39,0,1195;28,7,1371;47,0,1453;37,0,2921;27,5,6994;45,0,3474;34,0,3365;23,4,6731;42,0,2645;30,9,5293;49,0,1206;38,0,1461;28,6,3498;46,0,3785;36,0,3730;25,4,7461;44,0,3366;32,0,2646;21,3,5294;40,0,1238;29,7,1749;47,0,1749;37,0,3785;27,5,3730;45,0,1683;33,0,1323;22,4,2647;41,0,2651;31,11,5466;49,0,1386;38,0,2917;28,6,5962;47,0,2889;35,0,2709;24,5,5419;43,0,1325;32,0,2733;21,2,5482;40,0,1450;29,7,2981;48,0,3493;37,0,3402;26,5,7317;45,0,3222;34,0,2382;22,4,2733;41,0,2741;31,0,1458;20,1,3493;38,0,3749;28,6,7754;47,0,1674;35,0,3223;24,5,2390;42,0,1371;32,0,2774;22,3,5844;40,0,1874;29,7,5925;48,0,2885;37,0,1675;25,6,5275;44,0,1195;33,0,2395;23,4,2906;41,0,2986;31,10,6994;50,0,3490;39,0,3397;27,6,6795;46,0,2645;35,0,1197;24,4,2413;42,0,1461;32,0,3498;22,3,7570;41,0,3746;29,7,7493;48,0,3370;37,0,2646;26,6,5302;44,0,1366;33,0,2773;23,4,3498;42,0,1866;30,0,3747;20,2,3398;38,0,1323;27,7,2647;45,0,2715;35,0,1370;24,5,2773;43,0,2917;32,0,1866;21,3,5797;40,0,2709;29,7,5419;47,0,1357;36,0,2733;26,5,5482;45,0,1450';
    var UMALQURA_MASKS = '1365,683,2359,694,1398,876,2901,2730,2390,1182,2397,698,1461,938,2891,2710,1326,685,1389,2906,1874,3877,3722,3350,2646,2741,1716,3497,2962,2853,1611,2715,858,1753,1492,3493,3402,2709,1334,2421,756,1769,1748,1705,1333,605,1213,2490,948,2921,2858,2645,1197,2653,730,1753,3754,3732,3370,3158,1198,2669,1386,3413,3402,2707,1323,2651,1338,1717,3753,3410,3369,2645,1197,1389,2794,1764,3793,3490,2730,2394,730,1465,2994,1892,1737,1365,683,1243,2746,1460,3497,3410,2725,2349,621,2285,730,2773,2725,2635,1175,2359,694,2421,3433,3410,3221,2347,603,1243,2517,1490,3493,3402,2709,1357,2733,938,3026,3012,2953,2709,1325,1453,2922,1748,3529,3474,2726,2390,686,1389,874,2901,2730,2381,1181,2397,698,1461,1450,3413,2714,2350,622,1373,2778,1748,1701,2855,2637,1197,1389,2906,1876,3913,3730,3366,2646,854,1717,2986,2962,2853,1675,2715,1370,2778,1460,3497,2898,2714,1334,630,1397,2802,1748,1705,1365,685,1213,2490,1396,2921,2898,2709,1325,2653,1242,2777,1714,3733,3626,3222,2350,2733,1386,3429,3402,3349,1579,3163,1338,1717,3506,3428,3369,2645,1197,2413,2794,1768,3793,3492,3402,2666,730,1465,2930,2920,1745,1621,1195,2395,698,1461,3497,3410,3238,2382,1134,2397,1242,2773,2730,2637,1179,2359,1206,2421,3434,3410,2725,2379,683,1371,2777,1490,3525,3474,2853,1365,2741,1460,2985,1954,1861,1427,2731,1238,2518,1490,2981,2890,2709,1197,349,733,2522,1460,1449,1325,603,2231,374,1389,2922,2762,2710,1323,347,699,1462,3498,2964,3398,2701,1325,2717,1370,1877,1865,3859,3658,2710,1366,1717,2986,2964';
    var UMALQURA_START = -31826; /* epoch days of 1300-01-01 AH */
    function parseLunisolar(str) {
        return str.split(';').map(function (e) {
            var p = e.split(',');
            return { off: +p[0], leap: +p[1], mask: +p[2] };
        });
    }
    var LUNISOLAR = { chinese: parseLunisolar(CHINESE_TABLE), dangi: parseLunisolar(DANGI_TABLE) };
    var LUNI_Y0 = 1800, LUNI_Y1 = 2200;
    var UMA_MASKS = UMALQURA_MASKS.split(',').map(Number);
    var UMA_Y0 = 1300, UMA_Y1 = 1600;
    /* prefix sums of umalqura year lengths */
    var UMA_PREFIX = [0];
    for (var ui = 0; ui < UMA_MASKS.length; ui++) {
        var bits = 0, mm = UMA_MASKS[ui];
        while (mm) { bits += mm & 1; mm >>= 1; }
        UMA_PREFIX.push(UMA_PREFIX[ui] + 348 + bits);
    }

    /* ---- calendar definitions ----
       Each: months(year)->[[code,len],...], start(year)->epoch days,
       approx(days)->year estimate, leap(year)->bool,
       era(year,days)->[era,eraYear]|null, eraToYear(era,eraYear)->year|null,
       eras: list of era codes (empty = no eras), cycle:[years,months] */
    function gregorianFamily(offset, eraFn, eraToYearFn, eras) {
        return {
            months: function (y) {
                var iy = y + offset, out = [];
                for (var m = 1; m <= 12; m++) out.push([monthCodeOf(m), isoMonthLen(iy, m)]);
                return out;
            },
            start: function (y) { return isoToDays(y + offset, 1, 1); },
            approx: function (days) { return daysToIso(days).year - offset; },
            leap: function (y) { return isoLeap(y + offset); },
            era: eraFn, eraToYear: eraToYearFn, eras: eras, cycle: [1, 12]
        };
    }
    var JP_ERAS = [ /* [era, startDays, eraYearAtIsoYearOffset] newest first */
        ['reiwa', isoToDays(2019, 5, 1), 2018],
        ['heisei', isoToDays(1989, 1, 8), 1988],
        ['showa', isoToDays(1926, 12, 25), 1925],
        ['taisho', isoToDays(1912, 7, 30), 1911],
        ['meiji', isoToDays(1873, 1, 1), 1867]
    ];
    function islamicTabular(epochDays) {
        return {
            months: function (y) {
                var out = [];
                for (var m = 1; m <= 12; m++) {
                    var len = m === 12 ? (this.leap(y) ? 30 : 29) : (m % 2 === 1 ? 30 : 29);
                    out.push([monthCodeOf(m), len]);
                }
                return out;
            },
            start: function (y) { return epochDays + (y - 1) * 354 + floorDiv(3 + 11 * y, 30); },
            approx: function (days) { return floorDiv(days - epochDays, 354) + 1; },
            leap: function (y) { return mod(11 * y + 14, 30) < 11; },
            era: function (y) { return y > 0 ? ['ah', y] : ['bh', 1 - y]; },
            eraToYear: function (era, ey) {
                if (era === 'ah') return ey;
                if (era === 'bh') return 1 - ey;
                return null;
            },
            eras: ['ah', 'bh'], cycle: [1, 12]
        };
    }
    function copticFamily(epochIso, yearOffset, eraCode) {
        var epoch = isoToDays(epochIso[0], epochIso[1], epochIso[2]);
        return {
            months: function (y) {
                var out = [];
                for (var m = 1; m <= 12; m++) out.push([monthCodeOf(m), 30]);
                out.push(['M13', this.leap(y) ? 6 : 5]);
                return out;
            },
            start: function (y) {
                var yy = y - yearOffset;
                return epoch + (yy - 1) * 365 + floorDiv(yy, 4);
            },
            approx: function (days) { return floorDiv(days - epoch, 365) + 1 + yearOffset; },
            leap: function (y) { return mod(y - yearOffset, 4) === 3; },
            era: function (y) { return [eraCode, y]; },
            eraToYear: function (era, ey) { return era === eraCode ? ey : null; },
            eras: [eraCode], cycle: [1, 13]
        };
    }
    function hebrewLeap(y) { return mod(7 * y + 1, 19) < 7; }
    function hebrewNewYearRaw(y) {
        var months = floorDiv(235 * y - 234, 19);
        var parts = 12084 + 13753 * months;
        var day = 29 * months + floorDiv(parts, 25920);
        if (mod(3 * (day + 1), 7) < 3) day += 1;
        return day;
    }
    function hebrewStart0(y) {
        var d = hebrewNewYearRaw(y);
        if (hebrewNewYearRaw(y + 1) - d === 356) d += 2;
        else if (d - hebrewNewYearRaw(y - 1) === 382) d += 1;
        return d;
    }
    var HEBREW_EPOCH = isoToDays(2023, 9, 16) - hebrewStart0(5784);
    function persianLeap(y) {
        var r = mod(y, 33);
        return r === 1 || r === 5 || r === 9 || r === 13 || r === 17 || r === 22 || r === 26 || r === 30;
    }
    function lunisolarCal(id) {
        var table = LUNISOLAR[id];
        function entry(y) {
            if (y >= LUNI_Y0 && y <= LUNI_Y1) return table[y - LUNI_Y0];
            /* extrapolate: same position in 19-year cycle from nearest table year */
            var base = y < LUNI_Y0 ? LUNI_Y0 + mod(y - LUNI_Y0, 19) : LUNI_Y1 - mod(LUNI_Y1 - y, 19);
            return table[base - LUNI_Y0];
        }
        return {
            months: function (y) {
                var e = entry(y), out = [], ord = 0;
                for (var m = 1; m <= 12; m++) {
                    out.push([monthCodeOf(m), (e.mask >> ord) & 1 ? 30 : 29]); ord++;
                    if (e.leap === m) { out.push([monthCodeOf(m, true), (e.mask >> ord) & 1 ? 30 : 29]); ord++; }
                }
                return out;
            },
            start: function (y) { return isoToDays(y, 1, 1) + entry(y).off; },
            approx: function (days) { return daysToIso(days).year; },
            leap: function (y) { return entry(y).leap !== 0; },
            era: function () { return null; },
            eraToYear: function () { return null; },
            eras: [], cycle: [19, 235]
        };
    }
    var CAL = {
        'iso8601': gregorianFamily(0, function () { return null; }, function () { return null; }, []),
        'gregory': gregorianFamily(0,
            function (y) { return y > 0 ? ['ce', y] : ['bce', 1 - y]; },
            function (era, ey) { return (era === 'ce' || era === 'ad') ? ey : ((era === 'bce' || era === 'bc') ? 1 - ey : null); },
            ['ce', 'bce', 'ad', 'bc']),
        'buddhist': gregorianFamily(-543,
            function (y) { return ['be', y]; },
            function (era, ey) { return era === 'be' ? ey : null; },
            ['be']),
        'roc': gregorianFamily(1911,
            function (y) { return y > 0 ? ['roc', y] : ['broc', 1 - y]; },
            function (era, ey) { return era === 'roc' ? ey : (era === 'broc' ? 1 - ey : null); },
            ['roc', 'broc']),
        'japanese': gregorianFamily(0,
            function (y, days) {
                for (var i = 0; i < JP_ERAS.length; i++) {
                    if (days >= JP_ERAS[i][1]) return [JP_ERAS[i][0], y - JP_ERAS[i][2]];
                }
                return y > 0 ? ['ce', y] : ['bce', 1 - y];
            },
            function (era, ey) {
                for (var i = 0; i < JP_ERAS.length; i++) {
                    if (JP_ERAS[i][0] === era) return ey + JP_ERAS[i][2];
                }
                if (era === 'ce' || era === 'ad') return ey;
                if (era === 'bce' || era === 'bc') return 1 - ey;
                return null;
            },
            ['meiji', 'taisho', 'showa', 'heisei', 'reiwa', 'ce', 'bce', 'ad', 'bc']),
        'coptic': copticFamily([284, 8, 29], 0, 'am'),
        'ethiopic': (function () {
            var c = copticFamily([8, 8, 27], 0, 'am');
            /* two eras: aa (amete alem) ends where am begins;
               arithmetic year = aa eraYear - 5500 = am eraYear */
            c.era = function (y) { return y >= 1 ? ['am', y] : ['aa', y + 5500]; };
            c.eraToYear = function (era, ey) {
                if (era === 'am') return ey;
                if (era === 'aa') return ey - 5500;
                return null;
            };
            c.eras = ['aa', 'am'];
            return c;
        })(),
        'ethioaa': copticFamily([8, 8, 27], 5500, 'aa'),
        'indian': {
            months: function (y) {
                var out = [[monthCodeOf(1), this.leap(y) ? 31 : 30]];
                for (var m = 2; m <= 6; m++) out.push([monthCodeOf(m), 31]);
                for (var m2 = 7; m2 <= 12; m2++) out.push([monthCodeOf(m2), 30]);
                return out;
            },
            start: function (y) { return isoToDays(y + 78, 3, this.leap(y) ? 21 : 22); },
            approx: function (days) { return daysToIso(days).year - 78; },
            leap: function (y) { return isoLeap(y + 78); },
            era: function (y) { return ['shaka', y]; },
            eraToYear: function (era, ey) { return era === 'shaka' ? ey : null; },
            eras: ['shaka'], cycle: [1, 12]
        },
        'persian': {
            months: function (y) {
                var out = [];
                for (var m = 1; m <= 6; m++) out.push([monthCodeOf(m), 31]);
                for (var m2 = 7; m2 <= 11; m2++) out.push([monthCodeOf(m2), 30]);
                out.push([monthCodeOf(12), this.leap(y) ? 30 : 29]);
                return out;
            },
            start: function (y) {
                var n = y - 1, cycles = floorDiv(n, 33), rem = n - cycles * 33, leaps = cycles * 8;
                for (var r = 1; r <= rem; r++) if (persianLeap(r)) leaps++;
                return isoToDays(622, 3, 21) + n * 365 + leaps;
            },
            approx: function (days) { return daysToIso(days).year - 621; },
            leap: persianLeap,
            era: function (y) { return ['ap', y]; },
            eraToYear: function (era, ey) { return era === 'ap' ? ey : null; },
            eras: ['ap'], cycle: [1, 12]
        },
        'islamic-civil': islamicTabular(isoToDays(622, 7, 19)),
        'islamic-tbla': islamicTabular(isoToDays(622, 7, 18)),
        'islamic-umalqura': (function () {
            var civil = islamicTabular(isoToDays(622, 7, 19));
            return {
                months: function (y) {
                    if (y < UMA_Y0 || y > UMA_Y1) return civil.months(y);
                    var mask = UMA_MASKS[y - UMA_Y0], out = [];
                    for (var m = 1; m <= 12; m++) out.push([monthCodeOf(m), (mask >> (m - 1)) & 1 ? 30 : 29]);
                    return out;
                },
                start: function (y) {
                    if (y >= UMA_Y0 && y <= UMA_Y1 + 1) return UMALQURA_START + UMA_PREFIX[y - UMA_Y0];
                    return civil.start(y);
                },
                approx: civil.approx,
                leap: function (y) {
                    if (y < UMA_Y0 || y > UMA_Y1) return civil.leap(y);
                    return this.months(y).reduce(function (a, x) { return a + x[1]; }, 0) === 355;
                },
                era: civil.era, eraToYear: civil.eraToYear, eras: civil.eras, cycle: [1, 12]
            };
        })(),
        'hebrew': {
            months: function (y) {
                var diy = this.start(y + 1) - this.start(y);
                var heshvan = mod(diy, 10) === 5 ? 30 : 29;
                var kislev = mod(diy, 10) === 3 ? 29 : 30;
                var out = [['M01', 30], ['M02', heshvan], ['M03', kislev], ['M04', 29], ['M05', 30]];
                if (hebrewLeap(y)) out.push(['M05L', 30]);
                out.push(['M06', 29], ['M07', 30], ['M08', 29], ['M09', 30],
                         ['M10', 29], ['M11', 30], ['M12', 29]);
                return out;
            },
            start: function (y) { return HEBREW_EPOCH + hebrewStart0(y); },
            approx: function (days) { return daysToIso(days).year + 3761; },
            leap: hebrewLeap,
            era: function (y) { return ['am', y]; },
            eraToYear: function (era, ey) { return era === 'am' ? ey : null; },
            eras: ['am'], cycle: [19, 235]
        },
        'chinese': lunisolarCal('chinese'),
        'dangi': lunisolarCal('dangi')
    };
    var CALENDAR_IDS = ['buddhist', 'chinese', 'coptic', 'dangi', 'ethioaa',
        'ethiopic', 'gregory', 'hebrew', 'indian', 'islamic-civil',
        'islamic-tbla', 'islamic-umalqura', 'iso8601', 'japanese', 'persian', 'roc'];
    var CAL_ALIASES = { 'islamicc': 'islamic-civil', 'ethiopic-amete-alem': 'ethioaa' };

    function validMonthCode(calId, pc) {
        if (pc.leap) {
            if (calId === 'chinese' || calId === 'dangi') return pc.num <= 12;
            if (calId === 'hebrew') return pc.num === 5;
            return false;
        }
        if (calId === 'coptic' || calId === 'ethiopic' || calId === 'ethioaa')
            return pc.num <= 13;
        return pc.num <= 12;
    }
    function canonicalizeCalendar(id, forTemporal) {
        if (typeof id !== 'string') throw new TypeError('calendar must be a string');
        /* ASCII-only lowercase: dotted capital I etc. must not fold */
        var lower = '';
        for (var ci = 0; ci < id.length; ci++) {
            var ch = id.charAt(ci);
            lower += (ch >= 'A' && ch <= 'Z') ? ch.toLowerCase() : ch;
        }
        if (CAL_ALIASES[lower]) lower = CAL_ALIASES[lower];
        if (!forTemporal) {
            if (lower === 'islamic') return 'islamic-tbla';
            if (lower === 'islamic-rgsa') return null; /* ignored: locale default */
        }
        if (CAL[lower]) return lower;
        throw new RangeError('unsupported calendar: ' + id);
    }

    /* ---- generic calendar arithmetic on epoch days ---- */
    function calFields(calId, days) {
        var cal = CAL[calId];
        var y = cal.approx(days);
        var guard = 0;
        while (cal.start(y + 1) <= days && guard++ < 10000) y++;
        while (cal.start(y) > days && guard++ < 20000) y--;
        var months = cal.months(y);
        var rem = days - cal.start(y);
        var dayOfYear = rem + 1;
        for (var i = 0; i < months.length; i++) {
            if (rem < months[i][1]) {
                var era = cal.era(y, days);
                return {
                    year: y, month: i + 1, monthCode: months[i][0], day: rem + 1,
                    era: era ? era[0] : undefined, eraYear: era ? era[1] : undefined,
                    daysInMonth: months[i][1],
                    daysInYear: cal.start(y + 1) - cal.start(y),
                    monthsInYear: months.length, inLeapYear: cal.leap(y),
                    dayOfYear: dayOfYear
                };
            }
            rem -= months[i][1];
        }
        throw new RangeError('date out of calendar range');
    }
    /* Resolve {year|era+eraYear, month|monthCode, day} to epoch days.
       overflow: 'constrain' | 'reject'. Month may be ordinal or code. */
    function calDaysFromFields(calId, f, overflow) {
        var cal = CAL[calId];
        var year = f.year;
        if (cal.eras && cal.eras.length > 0 &&
            (f.era === undefined) !== (f.eraYear === undefined))
            throw new TypeError('era and eraYear must be provided together');
        if (!cal.eras || cal.eras.length === 0) {
            /* era/eraYear ignored for calendars without eras (from-bag) */
            f = Object.assign({}, f, { era: undefined, eraYear: undefined });
        }
        if (year === undefined) {
            if (f.era === undefined || f.eraYear === undefined)
                throw new TypeError('year (or era and eraYear) are required');
            year = cal.eraToYear(f.era, f.eraYear);
            if (year === null || year === undefined)
                throw new RangeError('invalid era "' + f.era + '" for calendar ' + calId);
        } else if (f.era !== undefined && f.eraYear !== undefined) {
            var ey = cal.eraToYear(f.era, f.eraYear);
            if (ey === null || ey === undefined)
                throw new RangeError('invalid era "' + f.era + '" for calendar ' + calId);
            if (ey !== year) throw new RangeError('era/eraYear does not match year');
        }
        var months = cal.months(year);
        if (f.month !== undefined && f.monthCode !== undefined) {
            var pc0 = parseMonthCode(f.monthCode);
            if (validMonthCode(calId, pc0)) {
                for (var ci = 0; ci < months.length; ci++) {
                    if (months[ci][0] === pc0.code && ci + 1 !== f.month)
                        throw new RangeError('month and monthCode conflict');
                }
            }
        }
        var idx = -1;
        if (f.monthCode !== undefined) {
            var pc = parseMonthCode(f.monthCode);
            if (!validMonthCode(calId, pc))
                throw new RangeError('invalid monthCode ' + pc.code + ' for calendar ' + calId);
            for (var i = 0; i < months.length; i++) if (months[i][0] === pc.code) idx = i;
            if (idx < 0) {
                if (overflow === 'reject')
                    throw new RangeError('monthCode ' + pc.code + ' does not exist in year ' + year + ' of ' + calId);
                /* constrain leap month to its regular counterpart */
                var fallback = calId === 'hebrew' && pc.code === 'M05L' ? 'M06' : monthCodeOf(pc.num);
                for (var j = 0; j < months.length; j++) if (months[j][0] === fallback) idx = j;
                if (idx < 0) idx = clamp(pc.num - 1, 0, months.length - 1);
            }
        } else if (f.month !== undefined) {
            if (f.month < 1 || (overflow === 'reject' && f.month > months.length))
                throw new RangeError('month value out of range');
            idx = clamp(f.month, 1, months.length) - 1;
        } else {
            throw new TypeError('month or monthCode is required');
        }
        var day = f.day === undefined ? 1 : f.day;
        if (day < 1 || (overflow === 'reject' && day > months[idx][1]))
            throw new RangeError('day value out of range');
        day = clamp(day, 1, months[idx][1]);
        var days = cal.start(year) + day - 1;
        for (var k = 0; k < idx; k++) days += months[k][1];
        return days;
    }
    function calAddMonthsFields(calId, f, n, overflow) {
        var cal = CAL[calId];
        var year = f.year, idx = f.month - 1 + n;
        var guard = 0;
        while (idx >= cal.months(year).length && guard++ < 200000) { idx -= cal.months(year).length; year++; }
        while (idx < 0 && guard++ < 400000) { year--; idx += cal.months(year).length; }
        var months = cal.months(year);
        var day = f.day;
        if (overflow === 'reject' && day > months[idx][1])
            throw new RangeError('day ' + day + ' does not exist in resulting month');
        day = Math.min(day, months[idx][1]);
        return calDaysFromFields(calId, { year: year, month: idx + 1, day: day }, 'constrain');
    }
    /* Add {years,months,weeks,days} to epoch days in calendar calId. */
    function calAdd(calId, days, dur, overflow) {
        var cal = CAL[calId];
        var years = dur.years || 0, months = dur.months || 0;
        var cycle = cal.cycle;
        if (Math.abs(months) > cycle[1]) {
            var cycles = Math.trunc(months / cycle[1]);
            years += cycles * cycle[0];
            months -= cycles * cycle[1];
        }
        var f = calFields(calId, days);
        var cur = days;
        if (years !== 0 || months !== 0) {
            /* Target year/month first, preserving original day-of-month
               until the final month (no intermediate constrain). */
            var targetYear = f.year + years;
            var targetMonths = cal.months(targetYear);
            var idx = -1, i;
            for (i = 0; i < targetMonths.length; i++)
                if (targetMonths[i][0] === f.monthCode) idx = i;
            if (idx < 0) {
                var pc = parseMonthCode(f.monthCode);
                var fallback = calId === 'hebrew' && f.monthCode === 'M05L' ? 'M06' : monthCodeOf(pc.num);
                for (i = 0; i < targetMonths.length; i++)
                    if (targetMonths[i][0] === fallback) idx = i;
                if (idx < 0) idx = clamp(f.month - 1, 0, targetMonths.length - 1);
                if (overflow === 'reject' && years !== 0)
                    throw new RangeError('monthCode ' + f.monthCode + ' does not exist in year ' + targetYear);
            }
            idx += months;
            var guard = 0;
            while (idx >= cal.months(targetYear).length && guard++ < 200000) {
                idx -= cal.months(targetYear).length; targetYear++;
            }
            while (idx < 0 && guard++ < 400000) {
                targetYear--; idx += cal.months(targetYear).length;
            }
            var tm = cal.months(targetYear);
            if (overflow === 'reject' && f.day > tm[idx][1])
                throw new RangeError('day ' + f.day + ' does not exist in resulting month');
            cur = calDaysFromFields(calId,
                { year: targetYear, month: idx + 1, day: Math.min(f.day, tm[idx][1]) },
                'constrain');
        }
        var extraDays = (dur.weeks || 0) * 7 + (dur.days || 0);
        return cur + extraDays;
    }
    function surpasses(sign, candFields, origDay, twoFields) {
        /* Compare candidate (year, month, origDay-unconstrained) to target. */
        var c;
        if (candFields.year !== twoFields.year) c = candFields.year < twoFields.year ? -1 : 1;
        else if (candFields.month !== twoFields.month) c = candFields.month < twoFields.month ? -1 : 1;
        else if (origDay !== twoFields.day) c = origDay < twoFields.day ? -1 : 1;
        else c = 0;
        return sign > 0 ? c > 0 : c < 0;
    }
    /* Difference in calendar units; largestUnit year|month|week|day. */
    function calUntil(calId, startDays, endDays, largestUnit) {
        if (startDays === endDays) return { years: 0, months: 0, weeks: 0, days: 0 };
        if (largestUnit === 'week' || largestUnit === 'day') {
            var diff = endDays - startDays, weeks = 0;
            if (largestUnit === 'week') { weeks = Math.trunc(diff / 7); diff -= weeks * 7; }
            return { years: 0, months: 0, weeks: weeks, days: diff };
        }
        var cal = CAL[calId];
        var one = calFields(calId, startDays), two = calFields(calId, endDays);
        var sign = endDays > startDays ? 1 : -1;
        var years = 0, months = 0;
        var diffYears = two.year - one.year;
        if (diffYears !== 0) {
            var inYear = 0;
            if (two.monthCode > one.monthCode) inYear = 1;
            else if (two.monthCode < one.monthCode) inYear = -1;
            else inYear = Math.sign(two.day - one.day);
            years = (inYear * sign < 0) ? diffYears - sign : diffYears;
        }
        if (largestUnit === 'month') {
            var cycle = cal.cycle;
            if (Math.abs(years) >= cycle[0]) {
                var cycles = Math.trunc(years / cycle[0]);
                months = cycles * cycle[1];
                years -= cycles * cycle[0];
            }
            /* remaining years (< one cycle) become months via the loop below;
               seed months with an estimate then adjust by surpass check */
            var seedYears = years; years = 0;
            months += seedYears * (calId === 'coptic' || calId === 'ethiopic' || calId === 'ethioaa' ? 13 : 12);
        }
        /* adjust years (largestUnit year) or seeded months so the candidate
           at the original day-of-month does not surpass the target */
        function candidate(y, m) {
            var d = calAdd(calId, startDays, { years: y, months: m }, 'constrain');
            return { days: d, fields: calFields(calId, d) };
        }
        var cand = candidate(years, months);
        var guard = 0;
        while (surpasses(sign, cand.fields, one.day, two) && guard++ < 100000) {
            if (largestUnit === 'year' && years !== 0) years -= sign; else months -= sign;
            cand = candidate(years, months);
        }
        guard = 0;
        for (;;) {
            var ny = years, nm = months;
            if (largestUnit === 'year') {
                /* try one more month first; years only via month overflow below */
                nm = months + sign;
            } else nm = months + sign;
            var nc = candidate(ny, nm);
            if (surpasses(sign, nc.fields, one.day, two) || guard++ > 100000) break;
            months = nm; cand = nc;
            if (largestUnit === 'year') {
                /* fold a full cycle of months back into years when exact */
                var cyc = cal.cycle;
                if (Math.abs(months) >= cyc[1]) {
                    var cc = Math.trunc(months / cyc[1]);
                    /* only fold if it does not change the candidate date */
                    var folded = candidate(years + cc * cyc[0], months - cc * cyc[1]);
                    if (folded.days === cand.days) {
                        years += cc * cyc[0]; months -= cc * cyc[1]; cand = folded;
                    }
                }
            }
        }
        var days = endDays - cand.days;
        return { years: years, months: months, weeks: 0, days: days };
    }

    /* ---- shared helpers for the overlay ---- */
    function toIntegerOrInfinity(v, what) {
        if (typeof v === 'bigint' || typeof v === 'symbol')
            throw new TypeError(what + ' must be a number');
        var n = Number(v);
        if (Number.isNaN(n)) return 0;
        if (!Number.isFinite(n)) throw new RangeError(what + ' must be finite');
        return Math.trunc(n);
    }
    function isObjectLike(v) { return v !== null && (typeof v === 'object' || typeof v === 'function'); }
    function getOverflow(options) {
        if (options === undefined) return 'constrain';
        if (!isObjectLike(options))
            throw new TypeError('options must be an object');
        var o = options.overflow;
        if (o === undefined) return 'constrain';
        if (typeof o === 'symbol') throw new TypeError('overflow must be a string');
        o = String(o);
        if (o !== 'constrain' && o !== 'reject')
            throw new RangeError('invalid overflow: ' + o);
        return o;
    }
    function checkOptionsAfter(options, fn) {
        if (options !== undefined && !isObjectLike(options)) {
            fn();
            throw new TypeError('options must be an object');
        }
    }
    function delegateFrom(nativeFn, value, options, probe) {
        if (typeof value !== 'string' &&
            (value === null || typeof value !== 'object'))
            throw new TypeError('invalid Temporal value');
        /* probe === true (ZonedDateTime): strings must not be probed
           without options, since the offset option changes whether
           the string is acceptable at all; native code parses the
           string before reading options there. For a property bag,
           probe with permissive options instead: the probe only
           validates the item before options are read, so an offset
           that the caller's offset option would accept must not
           throw here. An object probe is used as given. */
        var skipStringProbe = probe === true;
        var probeOptions = skipStringProbe
            ? { offset: 'prefer', disambiguation: 'compatible' }
            : probe;
        if (typeof value === 'string' && !skipStringProbe)
            nativeFn(value, probeOptions);
        if (!(skipStringProbe && typeof value === 'string'))
            checkOptionsAfter(options, function () {
                nativeFn(value, probeOptions);
            });
        return nativeFn(value, options);
    }
    /* ParseDateTimeUTCOffset grammar: sign, HH, optional MM, optional SS
       with optional fraction; separators must be consistent. */
    function validateUtcOffsetString(v) {
        var m = /^([+-])(\d{2})(?::(\d{2})(?::(\d{2})(?:[.,](\d{1,9}))?)?|(\d{2})(?:(\d{2})(?:[.,](\d{1,9}))?)?)?$/.exec(v);
        if (!m) throw new RangeError('invalid UTC offset: ' + v);
        var hh = +m[2], mm = +(m[3] || m[6] || 0), ss = +(m[4] || m[7] || 0);
        if (hh > 23 || mm > 59 || ss > 59)
            throw new RangeError('invalid UTC offset: ' + v);
    }
    function validateZdtOptions(options) {
        if (options === undefined) return;
        if (!isObjectLike(options)) throw new TypeError('options must be an object');
        var sets = {
            disambiguation: ['compatible', 'earlier', 'later', 'reject'],
            offset: ['prefer', 'use', 'ignore', 'reject'],
            overflow: ['constrain', 'reject']
        };
        ['disambiguation', 'offset', 'overflow'].forEach(function (k) {
            var v = options[k];
            if (v === undefined) return;
            if (typeof v === 'symbol') throw new TypeError(k + ' must be a string');
            v = String(v);
            if (sets[k].indexOf(v) < 0) throw new RangeError('invalid ' + k + ': ' + v);
        });
    }
    function readField(obj, name, required) {
        var v = obj[name];
        if (v === undefined) return undefined;
        if (name === 'era' || name === 'monthCode' || name === 'offset') {
            if (typeof v === 'string') return v;
            if (v !== null && (typeof v === 'object' || typeof v === 'function')) {
                var prim;
                var toPrim = v[Symbol.toPrimitive];
                if (toPrim !== undefined) prim = toPrim.call(v, 'string');
                else {
                    var ts = v.toString;
                    prim = typeof ts === 'function' ? ts.call(v) : undefined;
                    if (prim !== null && (typeof prim === 'object' || typeof prim === 'function')) {
                        var vo = v.valueOf;
                        prim = typeof vo === 'function' ? vo.call(v) : prim;
                    }
                }
                if (typeof prim === 'string') return prim;
            }
            throw new TypeError(name + ' must be a string');
        }
        if (name === 'calendar') {
            if (typeof v === 'symbol') throw new TypeError(name + ' must be a string');
            return String(v);
        }
        return toIntegerOrInfinity(v, name);
    }
    /* Parse a Temporal string's [u-ca=...] annotation; returns calendar id
       or undefined. Also strips it for native parsing. */
    function validateTemporalString(str) {
        if (str.indexOf('\u2212') >= 0)
            throw new RangeError('variant minus sign is not allowed');
        if (/^-000000/.test(str))
            throw new RangeError('minus zero extended year is not allowed');
        if (/[.,]\d{10,}/.test(str))
            throw new RangeError('more than 9 fractional digits');
        if (/\[[+-](\d{2}:\d{2}:\d{2}|\d{6})/.test(str))
            throw new RangeError('sub-minute offset in time zone annotation');
    }
    function validatePlainTimeString(str) {
        validateTemporalString(str);
        var s = extractCalendarAnnotation(str).stripped;
        s = s.replace(/\[[^\]]*\]/g, '').trim();
        var offM = /([+-])(\d{2})(?::?(\d{2}))?$/.exec(s);
        if (offM && (parseInt(offM[2], 10) > 23 ||
                     (offM[3] && parseInt(offM[3], 10) > 59)))
            throw new RangeError('invalid UTC offset in PlainTime string');
        var dim = [31,29,31,30,31,30,31,31,30,31,30,31];
        var m;
        if ((m = /^(\d{4})-(\d{2})$/.exec(s)) && +m[2] >= 1 && +m[2] <= 12)
            throw new RangeError('ambiguous PlainTime string');
        if ((m = /^(\d{2})(\d{2})$/.exec(s)) && +m[1] >= 1 && +m[1] <= 12 &&
            +m[2] >= 1 && +m[2] <= dim[+m[1]-1])
            throw new RangeError('ambiguous PlainTime string');
        if ((m = /^(\d{2})-(\d{2})$/.exec(s)) && +m[1] >= 1 && +m[1] <= 12 &&
            +m[2] >= 1 && +m[2] <= dim[+m[1]-1])
            throw new RangeError('ambiguous PlainTime string');
        if ((m = /^(\d{4})(\d{2})$/.exec(s)) && +m[2] >= 1 && +m[2] <= 12)
            throw new RangeError('ambiguous PlainTime string');
        return str;
    }
    function extractCalendarAnnotation(str) {
        validateTemporalString(str);
        /* All [u-ca=...] / [!u-ca=...] groups: the first one wins, later
           ones are ignored (even unknown calendars); all are stripped so
           the native ISO parser never sees them. Other annotations (time
           zone) stay in the stripped string. */
        var calendar = undefined, out = '', i = 0, calCount = 0, calCrit = false;
        while (i < str.length) {
            var open = str.indexOf('[', i);
            if (open < 0) { out += str.slice(i); break; }
            var close = str.indexOf(']', open);
            if (close < 0) { out += str.slice(i); break; }
            var body = str.slice(open + 1, close);
            var m = /^(!?)u-ca=(.*)$/.exec(body);
            if (m) {
                out += str.slice(i, open);
                calCount++;
                if (m[1] === '!') calCrit = true;
                if (calendar === undefined) calendar = m[2];
            } else {
                out += str.slice(i, close + 1);
            }
            i = close + 1;
        }
        if (calCount > 1 && calCrit)
            throw new RangeError('more than one calendar annotation, one critical');
        return { calendar: calendar, stripped: out };
    }
    /* Strip calendar annotations entirely (Instant/PlainTime ignore them,
       even critical/unknown ones). */
    function stripCalendarAnnotation(str) {
        return extractCalendarAnnotation(str).stripped;
    }
    function isoDateString(days) {
        var iso = daysToIso(days);
        var y = iso.year;
        var ys = y >= 0 && y <= 9999 ? ('000' + y).slice(-4)
            : (y < 0 ? '-' : '+') + ('00000' + Math.abs(y)).slice(-6);
        return ys + '-' + pad2(iso.month) + '-' + pad2(iso.day);
    }
    function isoTimeString(t) {
        var frac = ('00' + (t.millisecond || 0)).slice(-3) +
                   ('00' + (t.microsecond || 0)).slice(-3) +
                   ('00' + (t.nanosecond || 0)).slice(-3);
        frac = frac.replace(/0+$/, '');
        return pad2(t.hour) + ':' + pad2(t.minute) + ':' + pad2(t.second) +
               (frac ? '.' + frac : '');
    }
    function calendarNameOption(options) {
        if (options === undefined) return 'auto';
        if (!isObjectLike(options))
            throw new TypeError('options must be an object');
        var v = options.calendarName;
        if (v === undefined) return 'auto';
        if (typeof v === 'symbol') throw new TypeError('calendarName must be a string');
        v = String(v);
        if (v !== 'auto' && v !== 'always' && v !== 'never' && v !== 'critical')
            throw new RangeError('invalid calendarName: ' + v);
        return v;
    }
    function annotation(calId, opt) {
        if (opt === 'never') return '';
        if (opt === 'critical') return '[!u-ca=' + calId + ']';
        if (opt === 'always') return '[u-ca=' + calId + ']';
        return calId === 'iso8601' ? '' : '[u-ca=' + calId + ']';
    }

    /* ================= Temporal overlay ================= */
    var T = Temporal;
    var NPD = T.PlainDate, NPDT = T.PlainDateTime, NPYM = T.PlainYearMonth,
        NPMD = T.PlainMonthDay, NZDT = T.ZonedDateTime, NINST = T.Instant,
        NDUR = T.Duration, NPT = T.PlainTime;
    var nativeStatics = {
        PlainDate: { from: NPD.from, compare: NPD.compare },
        PlainDateTime: { from: NPDT.from, compare: NPDT.compare },
        PlainYearMonth: { from: NPYM.from, compare: NPYM.compare },
        PlainMonthDay: { from: NPMD.from },
        ZonedDateTime: { from: NZDT.from, compare: NZDT.compare }
    };
    /* true when value carries no non-iso calendar: native code validates
       strings/fields strictly, so delegate those paths unchanged */
    function isIsoLikeValue(value) {
        if (isTemporalDate(value)) return calOf(value) === 'iso8601';
        if (typeof value === 'string') {
            var ex = extractCalendarAnnotation(value);
            if (!ex.calendar) return true;
            /* duplicate annotations: native rejects the ignored second
               one, so route through the overlay stripper */
            var count = (value.match(/\[!?u-ca=/g) || []).length;
            return count <= 1 && ex.calendar.toLowerCase() === 'iso8601';
        }
        if (value !== null && typeof value === 'object') {
            if (typeof calReadCache !== 'undefined' && calReadCache.has(value))
                return false;
            var calProp = value.calendar;
            if (calProp === undefined) return true;
            /* Only a plain "iso8601" identifier can go to native code:
               a Temporal object (fast path must not read .calendar), an
               ISO date/time string, or another calendar all need the
               overlay conversion. */
            return typeof calProp === 'string' &&
                calProp.toLowerCase() === 'iso8601';
        }
        return true;
    }
    var store = new WeakMap(); /* obj -> {cal, refDays} (non-iso only) */
    var nativeCalIdGetters = {};
    function calOf(obj) {
        var s = store.get(obj);
        if (s) return s.cal;
        var k = kindOf(obj);
        var g = k && nativeCalIdGetters[k];
        if (g) {
            try {
                var id = g.call(obj);
                if (typeof id === 'string' && id !== 'iso8601')
                    return canonicalizeCalendar(id, true);
            } catch (e) { /* fall through */ }
        }
        return 'iso8601';
    }
    function tag(obj, cal, refDays) {
        if ((cal && cal !== 'iso8601') || refDays !== undefined)
            store.set(obj, { cal: cal || 'iso8601', refDays: refDays });
        return obj;
    }
    function isTemporalDate(v) {
        return v instanceof NPD || v instanceof NPDT || v instanceof NZDT ||
               v instanceof NPYM || v instanceof NPMD;
    }
    function nativeGetter(ctor, name) {
        var d = Object.getOwnPropertyDescriptor(ctor.prototype, name);
        return d && d.get;
    }
    var isoGetters = {};
    ['PlainDate', 'PlainDateTime', 'PlainYearMonth', 'PlainMonthDay', 'ZonedDateTime'].forEach(function (n) {
        isoGetters[n] = {};
        ['year', 'month', 'monthCode', 'day', 'hour', 'minute', 'second', 'millisecond',
         'microsecond', 'nanosecond', 'epochMilliseconds', 'timeZoneId'].forEach(function (f) {
            var g = nativeGetter(T[n], f);
            if (g) isoGetters[n][f] = g;
        });
    });
    function kindOf(obj) {
        if (obj instanceof NPD) return 'PlainDate';
        if (obj instanceof NPDT) return 'PlainDateTime';
        if (obj instanceof NZDT) return 'ZonedDateTime';
        if (obj instanceof NPYM) return 'PlainYearMonth';
        if (obj instanceof NPMD) return 'PlainMonthDay';
        return null;
    }
    /* epoch days of the ISO date carried by a native instance */
    function isoDaysOf(obj) {
        var s = store.get(obj);
        if (s && s.refDays !== undefined) return s.refDays;
        var kind = kindOf(obj), g = isoGetters[kind];
        if (kind === 'PlainMonthDay') {
            /* native MD: monthCode/day in reference year 1972 (iso) */
            var mc = g.monthCode ? parseMonthCode(g.monthCode.call(obj)).num : 1;
            return isoToDays(1972, mc, g.day.call(obj));
        }
        if (kind === 'PlainYearMonth') {
            return isoToDays(g.year.call(obj), g.month.call(obj),
                g.day ? g.day.call(obj) : 1);
        }
        return isoToDays(g.year.call(obj), g.month.call(obj), g.day.call(obj));
    }
    function makePlainDate(days, cal) {
        var iso = daysToIso(days);
        return tag(new NPD(iso.year, iso.month, iso.day), cal);
    }
    function makePlainDateTime(days, time, cal) {
        var iso = daysToIso(days);
        return tag(new NPDT(iso.year, iso.month, iso.day, time.hour || 0,
            time.minute || 0, time.second || 0, time.millisecond || 0,
            time.microsecond || 0, time.nanosecond || 0), cal);
    }
    function makeYearMonth(days, cal) {
        if (days < isoToDays(-271821, 4, 1) || days > isoToDays(275760, 9, 30))
            throw new RangeError('PlainYearMonth out of range');
        var iso = daysToIso(days);
        var obj = new NPYM(iso.year, iso.month, 'iso8601', iso.day);
        return tag(obj, cal, days);
    }
    function makeMonthDay(days, cal) {
        var iso = daysToIso(days);
        var obj = new NPMD(iso.month, iso.day, 'iso8601', iso.year);
        return tag(obj, cal, days);
    }
    function timeFieldsOf(obj) {
        var g = isoGetters[kindOf(obj)];
        if (!g || !g.hour) return { hour: 0, minute: 0, second: 0, millisecond: 0, microsecond: 0, nanosecond: 0 };
        return {
            hour: g.hour.call(obj), minute: g.minute.call(obj), second: g.second.call(obj),
            millisecond: g.millisecond.call(obj), microsecond: g.microsecond.call(obj),
            nanosecond: g.nanosecond.call(obj)
        };
    }
    /* ToTemporalCalendar string form: an ISO date/time string denotes the
       calendar in its [u-ca=...] annotation, defaulting to iso8601.
       Returns the calendar id, or undefined when the string is not a
       valid ISO Temporal string at all. */
    function calendarFromIsoString(v) {
        var ex = extractCalendarAnnotation(v);
        var s = ex.stripped.trim();
        if (!s || /^-000000/.test(s)) return undefined;
        /* reject malformed/unknown annotations like [?] or [!foo=bar];
           a bare time-zone annotation [UTC] / [+01:00] is fine */
        var ann = s.match(/\[[^\]]*\]/g) || [];
        for (var ai = 0; ai < ann.length; ai++) {
            var body = ann[ai].slice(1, -1);
            if (/^!/.test(body)) return undefined;
            if (!/^[A-Za-z][A-Za-z0-9_+\-]*(\/[A-Za-z0-9_+\-]+)*$/.test(body) &&
                !/^[+-]\d{2}(:?\d{2})?(:?\d{2}(\.\d+)?)?$/.test(body))
                return undefined;
        }
        var tries = [];
        if (s.indexOf('[') >= 0) tries.push(function () { return NZDT.from(s); });
        tries.push(function () { return NPDT.from(s); });
        tries.push(function () { return NINST.from(s); });
        tries.push(function () { return NPD.from(s); });
        tries.push(function () { return NPYM.from(s); });
        tries.push(function () { return NPMD.from(s); });
        /* PlainTime only for time-shaped strings: the native parser is
           lenient about date-like strings ("2020-13", "01-32") */
        if (/^[tT]/.test(s) || s.indexOf(':') >= 0 ||
            /^\d{2}(\d{2}(\d{2}([.,]\d+)?)?)?([zZ]|[+-]\d{2}(:?\d{2})?)?$/.test(s))
            tries.push(function () { return NPT.from(s); });
        for (var ti = 0; ti < tries.length; ti++) {
            try {
                tries[ti]();
                return ex.calendar ? canonicalizeCalendar(ex.calendar, true)
                                   : 'iso8601';
            } catch (e) { /* try next shape */ }
        }
        return undefined;
    }
    function calendarFromValue(v, strictCtor) {
        /* calendar property: string | Temporal object | {calendarId} | {calendar} */
        if (v === undefined) return undefined;
        if (typeof v === 'string') {
            if (strictCtor) return canonicalizeCalendar(v, true);
            try { return canonicalizeCalendar(v, true); } catch (e) {
                var fromIso = calendarFromIsoString(v);
                if (fromIso !== undefined) return fromIso;
                throw e;
            }
        }
        if (v !== null && typeof v === 'object') {
            if (isTemporalDate(v)) return calOf(v);
            if (typeof Intl !== 'undefined' &&
                ((Intl.Locale && v instanceof Intl.Locale) ||
                 (Intl.DateTimeFormat && v instanceof Intl.DateTimeFormat)))
                throw new TypeError('Intl object is not a calendar');
            if (typeof v.calendarId === 'string') return canonicalizeCalendar(v.calendarId, true);
            if (v.calendar !== undefined) return calendarFromValue(v.calendar);
            throw new TypeError('calendar property is required');
        }
        throw new TypeError('calendar must be a string or object');
    }
    /* ToTemporalTimeZoneIdentifier string form: an ISO date-time string
       denotes its [tz] annotation if present, else its UTC offset
       (Z -> "UTC"); a sub-minute offset is invalid. Plain identifiers
       and offset strings pass through unchanged for native validation.
       Non-strings pass through (native throws the right TypeError). */
    function tzFromValue(v) {
        if (typeof v !== 'string') return v;
        var s = v.trim();
        if (/^-000000/.test(s))
            throw new RangeError('minus zero is not a valid extended year');
        /* must look like a date-time (date + T + time) to be reinterpreted */
        if (!/^[+-]?\d{4,6}-?\d{2}-?\d{2}[tT ]\d/.test(s) &&
            !/^[+-]?\d{4,6}-\d{2}-\d{2}/.test(s))
            return v;
        var ex = extractCalendarAnnotation(s);
        var body = ex.stripped;
        var tzAnn = body.match(/\[([^\]]+)\]/);
        if (tzAnn) {
            var ann = tzAnn[1].replace(/^!/, '');
            if (/^[+-]\d{2}(:?\d{2})?(:\d{2}(\.\d+)?)?$/.test(ann)) {
                if (/:(\d{2})(\.\d+)?$/.test(ann) && ann.split(':').length > 2)
                    throw new RangeError('sub-minute offset in time zone annotation');
                return ann;
            }
            return ann;
        }
        var off = body.match(/([zZ]|[+-]\d{2}(?::?\d{2})?(?::\d{2}(?:[.,]\d+)?)?)$/);
        if (!off) return v; /* no offset/annotation: native rejects */
        var o = off[1];
        if (o === 'Z' || o === 'z') return 'UTC';
        var parts = o.slice(1).split(':');
        if (parts.length > 2)
            throw new RangeError('sub-minute UTC offset is not a valid time zone');
        if (parts.length === 1 && parts[0].length > 2) {
            if (parts[0].length > 4)
                throw new RangeError('sub-minute UTC offset is not a valid time zone');
            return o.charAt(0) + parts[0].slice(0, 2) + ':' + parts[0].slice(2);
        }
        if (parts.length === 1) return o + ':00';
        return o;
    }
    /* Options object with timeZone converted lazily through a Proxy, so
       native code still observes the same property reads in the same
       order; only the timeZone value is reinterpreted. */
    function optionsWithTz(options) {
        if (!options || typeof options !== 'object') return options;
        return new Proxy(options, {
            get: function (target, prop, receiver) {
                var val = target[prop];
                if (prop === 'timeZone' && typeof val === 'string')
                    return tzFromValue(val);
                return val;
            }
        });
    }
    /* Property bag with timeZone reinterpreted lazily (see optionsWithTz);
       Temporal instances and strings pass through. */
    function bagWithTz(value) {
        if (typeof value === 'string') return stripCalendarAnnotation(value);
        if (!value || typeof value !== 'object' || isTemporalDate(value))
            return value;
        return new Proxy(value, {
            get: function (target, prop, receiver) {
                var val = target[prop];
                if (prop === 'timeZone') return tzFromValue(val);
                if (prop === 'calendar' && val !== undefined) {
                    try { return calendarFromValue(val); }
                    catch (e) { return val; }
                }
                return val;
            }
        });
    }

    /* with() fields: RejectObjectWithCalendarOrTimeZone reads calendar
       then timeZone exactly once; the Proxy then hides both from native
       code so they are not read a second time. */
    function withFieldsArg(fields) {
        if (fields === null || typeof fields !== 'object') return fields;
        if (isTemporalDate(fields) || fields instanceof NPT ||
            fields instanceof NDUR || fields instanceof NINST)
            throw new TypeError('Temporal object is not allowed in with() fields');
        if (fields.calendar !== undefined)
            throw new TypeError('calendar is not allowed in with() fields');
        if (fields.timeZone !== undefined)
            throw new TypeError('timeZone is not allowed in with() fields');
        return new Proxy(fields, {
            get: function (target, prop, receiver) {
                if (prop === 'calendar' || prop === 'timeZone')
                    return undefined;
                return target[prop];
            }
        });
    }
    function otherIsNonIso(other) {
        if (isTemporalDate(other)) return calOf(other) !== 'iso8601';
        if (typeof other === 'string') {
            var ex = extractCalendarAnnotation(other);
            return !!ex.calendar &&
                canonicalizeCalendar(ex.calendar, true) !== 'iso8601';
        }
        return false;
    }
    function isoOtherArg(other, names) {
        if (isTemporalDate(other)) {
            if (!names) return other;
            var iso = daysToIso(isoDaysOf(other)), tf = timeFieldsOf(other);
            var bag = { calendar: 'iso8601' };
            names.forEach(function (n) {
                if (n === 'year') bag.year = iso.year;
                else if (n === 'month') bag.month = iso.month;
                else if (n === 'day') bag.day = iso.day;
                else if (n === 'monthCode')
                    bag.monthCode = 'M' + (iso.month < 10 ? '0' : '') + iso.month;
                else if (n === 'offset') bag.offset = other.offset;
                else if (n === 'timeZone') bag.timeZone = other.timeZoneId;
                else bag[n] = tf[n];
            });
            return bag;
        }
        if (typeof other === 'string') return stripCalendarAnnotation(other);
        if (names && other !== null && typeof other === 'object') {
            var bag = sanitizeBagNames(other, names);
            if (bag) return bag;
            return other; /* non-iso bag: native throws calendar error */
        }
        return bagWithTz(other);
    }
    /* Calendar id of a property bag, or null when it carries none.
       The calendar is cached so parseDateLike does not re-read it. */
    function bagCalendarId(other) {
        if (other === null || typeof other !== 'object' ||
            isTemporalDate(other))
            return null;
        var calProp = other.calendar;
        if (calProp === undefined) return null;
        var cal = calendarIdFromProp(calProp);
        if (cal !== 'iso8601') calReadCache.set(other, cal);
        return cal;
    }
    function parseOffsetSeconds(str) {
        var m = /^([+-])(\d{2})(?::?(\d{2}))?(?::?(\d{2})(?:[.,](\d+))?)?$/
            .exec(String(str).trim());
        if (!m) return null;
        var sec = (+m[2]) * 3600 + (+(m[3] || 0)) * 60 + (+(m[4] || 0));
        if (m[5]) sec += (+('0.' + m[5]));
        return (m[1] === '-' ? -1 : 1) * sec;
    }
    /* Build a ZonedDateTime from a parsed non-iso bag: the ISO wall
       date/time plus the bag's timeZone/offset, tagged with its calendar.
       A bag offset must match exactly (no minute-rounding fuzz). */
    function zonedFromBag(other, parsed) {
        var tz = tzFromValue(other.timeZone);
        if (tz === undefined) throw new TypeError('timeZone is required');
        var offset = other.offset;
        var str = isoDateString(parsed.days) + 'T' + isoTimeString(parsed.time);
        if (offset !== undefined) {
            if (parseOffsetSeconds(offset) === null && offset !== 'Z' && offset !== 'z')
                throw new RangeError('invalid offset string: ' + offset);
            str += offset;
        }
        str += '[' + tz + ']';
        var result = NZDT.from(str);
        if (offset !== undefined) {
            var want = (offset === 'Z' || offset === 'z') ? 0
                : parseOffsetSeconds(offset);
            if (parseOffsetSeconds(result.offset) !== want)
                throw new RangeError('offset does not match time zone');
        }
        return tag(result, parsed.cal);
    }
    /* with() iso path: read fields once alphabetically into a plain bag
       (calendar/timeZone rejected first), so native code reads options
       after fields and validates algorithmically after options. */
    function sanitizeWithFields(fields, names) {
        if (fields === null || typeof fields !== 'object') return null;
        if (isTemporalDate(fields) || fields instanceof NPT ||
            fields instanceof NDUR || fields instanceof NINST)
            throw new TypeError('Temporal object is not allowed in with() fields');
        if (fields.calendar !== undefined)
            throw new TypeError('calendar is not allowed in with() fields');
        if (fields.timeZone !== undefined)
            throw new TypeError('timeZone is not allowed in with() fields');
        var bag = {}, any = false;
        names.forEach(function (n) {
            var v = readField(fields, n);
            if (n === 'monthCode' && v !== undefined &&
                !/^M\d\dL?$/.test(v))
                throw new RangeError('invalid monthCode');
            if (n === 'offset' && v !== undefined)
                validateUtcOffsetString(v);
            if (v !== undefined) { bag[n] = v; any = true; }
        });
        return { bag: bag, any: any };
    }
    function callWithNative(self, kind, fields, names, options) {
        var s = sanitizeWithFields(fields, names);
        if (!s) return nativeMethod(kind, 'with').call(self, fields, options);
        if (!s.any) throw new TypeError('with() fields must not be empty');
        if (options !== undefined &&
            !isObjLike(options)) {
            nativeMethod(kind, 'with').call(self, s.bag, undefined);
            throw new TypeError('options must be an object');
        }
        return nativeMethod(kind, 'with').call(self, s.bag, options);
    }
    /* Read string/number options in spec order into a plain object;
       native validation then happens after all reads. */
    function toStringOption(v) {
        if (typeof v === 'symbol') throw new TypeError('cannot convert Symbol to string');
        if (v !== null && (typeof v === 'object' || typeof v === 'function')) {
            var prim, toPrim = v[Symbol.toPrimitive];
            if (toPrim !== undefined) prim = toPrim.call(v, 'string');
            else {
                var ts = v.toString;
                prim = typeof ts === 'function' ? ts.call(v) : undefined;
                if (prim !== null && (typeof prim === 'object' || typeof prim === 'function')) {
                    var vo = v.valueOf;
                    prim = typeof vo === 'function' ? vo.call(v) : prim;
                }
            }
            if (typeof prim === 'symbol')
                throw new TypeError('cannot convert Symbol to string');
            return String(prim);
        }
        return String(v);
    }
    function isObjLike(v) {
        return v !== null && (typeof v === 'object' || typeof v === 'function');
    }
    function readOptionsInOrder(options, spec) {
        if (options === undefined) return undefined;
        if (!isObjLike(options))
            throw new TypeError('options must be an object');
        var opts = {};
        spec.forEach(function (pair) {
            var v = options[pair[0]];
            if (v === undefined) return;
            if (pair[1] === 'number') opts[pair[0]] = +v;
            else if (pair[1] === 'raw') opts[pair[0]] = v;
            else if (pair[1] === 'frac')
                opts[pair[0]] = typeof v === 'number' ? v : toStringOption(v);
            else opts[pair[0]] = toStringOption(v);
        });
        return opts;
    }
    function checkPdtRange(result) {
        var days = isoDaysOf(result), tf = timeFieldsOf(result);
        var minDays = isoToDays(-271821, 4, 19);
        var maxDays = isoToDays(275760, 9, 13);
        var tns = ((tf.hour * 3600 + tf.minute * 60 + tf.second) * 1e9 +
            tf.millisecond * 1e6 + tf.microsecond * 1e3 + tf.nanosecond);
        if (days < minDays || days > maxDays ||
            (days === minDays && tns === 0))
            throw new RangeError('PlainDateTime is outside the valid range');
        return result;
    }
    function validateMonthDayString(str) {
        var t = str.trim();
        var calAnn = null;
        var body = t.replace(/\[(!?)([^\]]+)\]/g, function (m, bang, inner) {
            var cm = /^u-ca=(.*)$/i.exec(inner);
            if (cm && calAnn === null) calAnn = cm[1];
            return '';
        });
        var monthDayOnly = /^(--)?\d{2}-?\d{2}$/.test(body) ||
            /^\d{4}$/.test(body);
        if (monthDayOnly && calAnn !== null &&
            calAnn.toLowerCase() !== 'iso8601')
            throw new RangeError('invalid PlainMonthDay string: ' + str);
        if (!/[tT ]/.test(body) &&
            /(Z|z|[+-]\d{2}(:?\d{2})?(:\d{2}([.,]\d+)?)?)$/.test(body) &&
            !/^[+-]\d{6}(-\d{2}-\d{2})?$/.test(body) &&
            !/^\d{4}-\d{2}-\d{2}$/.test(body) &&
            !/^(--)?\d{2}-?\d{2}$/.test(body))
            throw new RangeError(
                'UTC offset without time is not valid for PlainMonthDay');
    }
    function sanitizeTimeBag(time) {
        if (time === null || typeof time !== 'object' || isTemporalDate(time) ||
            time instanceof NPT)
            return time;
        var bag = {};
        ['hour','microsecond','millisecond','minute','nanosecond','second']
            .forEach(function (n) {
                var v = readField(time, n);
                if (v !== undefined) bag[n] = v;
            });
        return bag;
    }
    var calReadCache = new WeakMap();
    function calendarIdFromProp(calProp) {
        if (calProp === undefined) return 'iso8601';
        if (calProp instanceof NDUR || calProp instanceof NINST ||
            calProp instanceof NPT)
            throw new TypeError('calendar must be a string or date-like object');
        try { return calendarFromValue(calProp); }
        catch (e) {
            if (typeof Intl !== 'undefined' &&
                ((Intl.Locale && calProp instanceof Intl.Locale) ||
                 (Intl.DateTimeFormat && calProp instanceof Intl.DateTimeFormat)))
                throw e;
            if (calProp !== null && typeof calProp === 'object' &&
                typeof calProp.toString === 'function' &&
                calProp.toString !== Object.prototype.toString)
                return canonicalizeCalendar(toStringOption(calProp), true);
            throw e;
        }
    }
    /* Read a property bag once alphabetically (calendar first) into a
       plain bag for native code. Returns null for non-iso calendars
       (calendar cached so parseDateLike does not re-read it). */
    function sanitizeBagNames(value, names) {
        if (value === null || typeof value !== 'object' || isTemporalDate(value))
            return null;
        var calProp = value.calendar;
        var cal = calendarIdFromProp(calProp);
        if (cal !== 'iso8601') { calReadCache.set(value, cal); return null; }
        var bag = {};
        if (calProp !== undefined) bag.calendar = 'iso8601';
        names.forEach(function (n) {
            var v;
            if (n === 'timeZone') v = tzFromValue(value.timeZone);
            else v = readField(value, n);
            if (n === 'monthCode' && v !== undefined &&
                !/^M\d\dL?$/.test(v))
                throw new RangeError('invalid monthCode');
            if (n === 'offset' && v !== undefined)
                validateUtcOffsetString(v);
            if (v !== undefined) bag[n] = v;
        });
        return bag;
    }
    var DATE_NAMES = ['day','month','monthCode','year'];
    var DATETIME_NAMES = ['day','hour','microsecond','millisecond','minute',
        'month','monthCode','nanosecond','second','year'];
    var ZONED_NAMES = ['day','hour','microsecond','millisecond','minute',
        'month','monthCode','nanosecond','offset','second','timeZone','year'];
    function readFromOptions(options, spec) {
        if (options === undefined) return undefined;
        if (!isObjLike(options))
            throw new TypeError('options must be an object');
        return readOptionsInOrder(options, spec);
    }
    /* Parse a date-like value into {days, cal, time?, kind}.
       kindHint: 'date' | 'datetime' | 'yearmonth' | 'monthday' | 'zoned' */
    function parseDateLike(value, overflow, requireDay, withTime) {
        if (isTemporalDate(value)) {
            return { days: isoDaysOf(value), cal: calOf(value), time: timeFieldsOf(value),
                     kind: kindOf(value), obj: value };
        }
        if (typeof value === 'string') {
            var ex = extractCalendarAnnotation(value);
            var cal = ex.calendar ? canonicalizeCalendar(ex.calendar, true) : 'iso8601';
            var stripped = ex.stripped;
            if (cal !== 'iso8601' &&
                /^[+-]?\d{4,6}-\d{2}(\[|$)/.test(stripped.trim()))
                throw new RangeError(
                    'calendar annotation requires a full date for PlainYearMonth');
            if (cal !== 'iso8601' &&
                /^--?\d{2}-?\d{2}(\[|$)/.test(stripped.trim()))
                throw new RangeError(
                    'calendar annotation requires a full date for PlainMonthDay');
            /* date-time or zoned string: let native parse the ISO part */
            var native = null, kind = 'PlainDate';
            var trimmed = stripped.trim();
            var noAnn = trimmed.replace(/\[[^\]]*\]/g, '');
            var hasT = noAnn.indexOf('T') >= 0 || noAnn.indexOf('t') >= 0;
            var digitCount = 0, dashCount = 0;
            for (var si = 0; si < noAnn.length; si++) {
                var sc = noAnn.charAt(si);
                if (sc >= '0' && sc <= '9') digitCount++;
                if (sc === '-') dashCount++;
            }
            try {
                if (trimmed.indexOf('[') >= 0 && hasT) {
                    native = NZDT.from(stripped); kind = 'ZonedDateTime';
                } else if (hasT || noAnn.indexOf(':') >= 0) {
                    native = NPDT.from(stripped); kind = 'PlainDateTime';
                } else if (/^[+-]?\d{4,6}-\d{2}(\[|$)/.test(trimmed) ||
                           /^[+-]\d{8}(\[|$)/.test(trimmed) ||
                           /^\d{6}(\[|$)/.test(trimmed) ||
                           (dashCount === 1 && digitCount >= 6)) {
                    native = NPYM.from(stripped); kind = 'PlainYearMonth';
                } else if (digitCount === 4 && dashCount <= 3) {
                    native = NPMD.from(stripped); kind = 'PlainMonthDay';
                } else {
                    native = NPD.from(stripped);
                }
            } catch (e) {
                /* PlainYearMonth/MonthDay strings in non-iso calendars carry a
                   full reference date; PlainDate parse covers that */
                native = NPD.from(stripped); kind = 'PlainDate';
            }
            return { days: isoDaysOf(native), cal: cal, time: timeFieldsOf(native),
                     kind: kind, obj: native };
        }
        if (value !== null && typeof value === 'object') {
            var cal2 = calReadCache.get(value);
            if (cal2 !== undefined) calReadCache.delete(value);
            else {
                cal2 = calendarIdFromProp(value.calendar);
            }
            /* alphabetical field order (observable) */
            var f = {}, time = { hour: 0, minute: 0, second: 0,
                millisecond: 0, microsecond: 0, nanosecond: 0 };
            f.day = readField(value, 'day');
            if (ERA_NAMES[cal2]) {
                f.era = readField(value, 'era');
                f.eraYear = readField(value, 'eraYear');
            }
            if (withTime !== false) {
                time.hour = readField(value, 'hour') || 0;
                time.microsecond = readField(value, 'microsecond') || 0;
                time.millisecond = readField(value, 'millisecond') || 0;
                time.minute = readField(value, 'minute') || 0;
            }
            f.month = readField(value, 'month');
            f.monthCode = readField(value, 'monthCode');
            if (withTime !== false) {
                time.nanosecond = readField(value, 'nanosecond') || 0;
                time.second = readField(value, 'second') || 0;
            }
            f.year = readField(value, 'year');
            if (f.day === undefined) {
                if (requireDay) throw new TypeError('day is required');
                f.day = 1;
            }
            var days = calDaysFromFields(cal2, f, overflow || 'constrain');
            return { days: days, cal: cal2, time: time, kind: 'fields', fields: f };
        }
        throw new TypeError('invalid Temporal date value');
    }
    function parseDuration(value) {
        var d;
        if (value instanceof NDUR) d = value;
        else d = NDUR.from(value);
        return {
            years: d.years, months: d.months, weeks: d.weeks, days: d.days,
            hours: d.hours, minutes: d.minutes, seconds: d.seconds,
            milliseconds: d.milliseconds, microseconds: d.microseconds,
            nanoseconds: d.nanoseconds, obj: d
        };
    }
    function negateDur(d) {
        var o = {};
        ['years','months','weeks','days','hours','minutes','seconds',
         'milliseconds','microseconds','nanoseconds'].forEach(function (k) { o[k] = -d[k]; });
        return o;
    }
    function durToTemporal(d) {
        return new NDUR(d.years || 0, d.months || 0, d.weeks || 0, d.days || 0,
            d.hours || 0, d.minutes || 0, d.seconds || 0, d.milliseconds || 0,
            d.microseconds || 0, d.nanoseconds || 0);
    }
    function getLargestUnit(options, def, allowed, allowString) {
        if (options === undefined) return def;
        if (typeof options === 'string' && allowString)
            options = { largestUnit: options };
        if (!isObjectLike(options))
            throw new TypeError('options must be an object');
        var u = options.largestUnit;
        if (u === undefined) return def;
        if (typeof u === 'symbol') throw new TypeError('largestUnit must be a string');
        u = String(u);
        var singular = { years: 'year', months: 'month', weeks: 'week', days: 'day',
            hours: 'hour', minutes: 'minute', seconds: 'second',
            milliseconds: 'millisecond', microseconds: 'microsecond', nanoseconds: 'nanosecond' };
        if (singular[u]) u = singular[u];
        if (u === 'auto') return def;
        if (allowed.indexOf(u) < 0) throw new RangeError('invalid largestUnit: ' + u);
        return u;
    }
    function hasRounding(options) {
        if (!options || typeof options !== 'object') return false;
        return options.smallestUnit !== undefined || options.roundingIncrement !== undefined ||
               options.roundingMode !== undefined;
    }
    /* date+time difference for PDT/ZDT wall clock, largestUnit >= day */
    function dateTimeUntil(cal, startDays, startTime, endDays, endTime, largestUnit) {
        var sign = 1;
        var startSec = startTime.hour * 3600 + startTime.minute * 60 + startTime.second;
        var endSec = endTime.hour * 3600 + endTime.minute * 60 + endTime.second;
        var startNs = startTime.millisecond * 1e6 + startTime.microsecond * 1e3 + startTime.nanosecond;
        var endNs = endTime.millisecond * 1e6 + endTime.microsecond * 1e3 + endTime.nanosecond;
        var totalStart = startDays * 86400 + startSec, totalEnd = endDays * 86400 + endSec;
        if (totalEnd < totalStart || (totalEnd === totalStart && endNs < startNs)) sign = -1;
        var adjEndDays = endDays;
        var timeDiffSec = (endSec - startSec), timeDiffNs = endNs - startNs;
        if (sign > 0 && (timeDiffSec < 0 || (timeDiffSec === 0 && timeDiffNs < 0))) {
            adjEndDays -= 1; timeDiffSec += 86400;
        } else if (sign < 0 && (timeDiffSec > 0 || (timeDiffSec === 0 && timeDiffNs > 0))) {
            adjEndDays += 1; timeDiffSec -= 86400;
        }
        if (timeDiffNs < 0 && sign > 0) { timeDiffNs += 1e9; timeDiffSec -= 1; }
        if (timeDiffNs > 0 && sign < 0) { timeDiffNs -= 1e9; timeDiffSec += 1; }
        var dateDur = calUntil(cal, startDays, adjEndDays, largestUnit);
        var absSec = Math.abs(timeDiffSec);
        var h = Math.floor(absSec / 3600), mi = Math.floor(absSec % 3600 / 60), se = absSec % 60;
        var absNs = Math.abs(timeDiffNs);
        return {
            years: dateDur.years, months: dateDur.months, weeks: dateDur.weeks, days: dateDur.days,
            hours: sign * h, minutes: sign * mi, seconds: sign * se,
            milliseconds: sign * Math.floor(absNs / 1e6),
            microseconds: sign * Math.floor(absNs % 1e6 / 1e3),
            nanoseconds: sign * (absNs % 1e3)
        };
    }
    /* merged-fields computation for with() */
    function withFields(cal, curDays, fields, overflow, kind) {
        if (fields === null || typeof fields !== 'object')
            throw new TypeError('fields must be an object');
        if (fields.calendar !== undefined) {
            var fc = calendarFromValue(fields.calendar);
            if (fc !== cal)
                throw new RangeError('calendar of fields does not match instance calendar');
        }
        var cur = calFields(cal, curDays);
        var has = function (k) { return fields[k] !== undefined; };
        var anyField = ['year','era','eraYear','month','monthCode','day',
            'hour','minute','second','millisecond','microsecond','nanosecond']
            .some(has);
        if (!anyField) throw new TypeError('Must specify at least one calendar field.');
        var f = { year: cur.year, era: cur.era, eraYear: cur.eraYear,
                  month: cur.month, monthCode: cur.monthCode, day: cur.day };
        if (has('era') || has('eraYear')) {
            var calObj = CAL[cal];
            if (!calObj.eras || calObj.eras.length === 0)
                throw new TypeError('era/eraYear are invalid for calendar ' + cal);
            if (!has('era') || !has('eraYear'))
                throw new TypeError('era and eraYear must be provided together');
            f.era = readField(fields, 'era'); f.eraYear = readField(fields, 'eraYear');
            if (!has('year')) f.year = undefined;
        }
        if (has('year')) {
            f.year = readField(fields, 'year');
            if (!has('era')) { f.era = undefined; f.eraYear = undefined; }
        }
        if (!has('year') && !has('era')) { f.era = undefined; f.eraYear = undefined; }
        if (has('month') && has('monthCode')) {
            f.month = readField(fields, 'month');
            f.monthCode = readField(fields, 'monthCode');
        } else if (has('month')) { f.month = readField(fields, 'month'); f.monthCode = undefined; }
        else if (has('monthCode')) { f.monthCode = readField(fields, 'monthCode'); f.month = undefined; }
        else { f.month = undefined; /* monthCode from instance wins */ }
        if (has('day')) f.day = readField(fields, 'day');
        if (kind === 'yearmonth') f.day = 1;
        return calDaysFromFields(cal, f, overflow);
    }

    function saveProto(ctor) {
        var saved = {}, proto = ctor.prototype;
        Object.getOwnPropertyNames(proto).forEach(function (n) {
            saved[n] = Object.getOwnPropertyDescriptor(proto, n);
        });
        return saved;
    }
    var savedProto = {
        PlainDate: saveProto(NPD), PlainDateTime: saveProto(NPDT),
        PlainYearMonth: saveProto(NPYM), PlainMonthDay: saveProto(NPMD),
        ZonedDateTime: saveProto(NZDT), Instant: saveProto(NINST),
        Duration: saveProto(NDUR), PlainTime: saveProto(NPT)
    };
    function nativeMethod(kind, name) {
        var d = savedProto[kind][name];
        return d && d.value;
    }
    function defineGetter(proto, name, fn) {
        Object.defineProperty(proto, name, {
            get: fn, set: undefined, enumerable: false, configurable: true
        });
    }
    function defineMethod(proto, name, fn, len) {
        /* method shorthand: no .prototype, not a constructor, like builtins */
        var holder = { m() { return fn.apply(this, arguments); } };
        var wrapped = holder.m;
        Object.defineProperty(wrapped, 'name', { value: name, configurable: true });
        if (len !== undefined) Object.defineProperty(wrapped, 'length', { value: len, configurable: true });
        Object.defineProperty(proto, name, {
            value: wrapped, writable: true, enumerable: false, configurable: true
        });
        return wrapped;
    }
    /* calendar-aware getters for a date-carrying prototype */
    function patchDateGetters(ctor, kind) {
        var proto = ctor.prototype;
        var nativeGetters = {};
        ['year','month','monthCode','day','era','eraYear','calendarId','daysInMonth',
         'daysInYear','monthsInYear','inLeapYear','dayOfYear','dayOfWeek',
         'weekOfYear','yearOfWeek','daysInWeek'].forEach(function (n) {
            nativeGetters[n] = nativeGetter(ctor, n);
        });
        if (nativeGetters.calendarId) nativeCalIdGetters[kind] = nativeGetters.calendarId;
        var field = function (name) {
            return function () {
                if (!isTemporalDate(this)) throw new TypeError('incompatible receiver');
                var cal = calOf(this);
                if (cal === 'iso8601') {
                    var g = nativeGetters[name];
                    if (g) return g.call(this);
                    if (name === 'daysInWeek') return 7;
                    return undefined;
                }
                var days = isoDaysOf(this);
                var f = calFields(cal, days);
                switch (name) {
                    case 'year': return f.year;
                    case 'month': return f.month;
                    case 'monthCode': return f.monthCode;
                    case 'day': return f.day;
                    case 'era': return f.era;
                    case 'eraYear': return f.eraYear;
                    case 'calendarId': return cal;
                    case 'daysInMonth': return f.daysInMonth;
                    case 'daysInYear': return f.daysInYear;
                    case 'monthsInYear': return f.monthsInYear;
                    case 'inLeapYear': return f.inLeapYear;
                    case 'dayOfYear': return f.dayOfYear;
                    case 'dayOfWeek': return mod(days + 3, 7) + 1;
                    case 'daysInWeek': return 7;
                    case 'weekOfYear': return undefined;
                    case 'yearOfWeek': return undefined;
                }
                return undefined;
            };
        };
        ['year','month','monthCode','day','era','eraYear','calendarId','daysInMonth',
         'daysInYear','monthsInYear','inLeapYear','dayOfYear','dayOfWeek',
         'weekOfYear','yearOfWeek','daysInWeek'].forEach(function (name) {
            if (kind === 'PlainMonthDay' &&
                ['year','month','daysInMonth','daysInYear','monthsInYear','inLeapYear',
                 'dayOfYear','dayOfWeek','weekOfYear','yearOfWeek','daysInWeek'].indexOf(name) >= 0)
                return;
            if (kind === 'PlainYearMonth' &&
                ['day','dayOfYear','dayOfWeek','weekOfWeek','weekOfYear','yearOfWeek','daysInWeek'].indexOf(name) >= 0)
                return;
            defineGetter(proto, name, field(name));
        });
        if (kind === 'PlainYearMonth') {
            var nativeRefDay = nativeGetter(ctor, 'referenceISODay');
            defineGetter(proto, 'referenceISODay', function () {
                var st = store.get(this);
                if (st && st.refDays !== undefined)
                    return daysToIso(st.refDays).day;
                return nativeRefDay ? nativeRefDay.call(this) : 1;
            });
        }
        if (kind === 'PlainMonthDay') {
            var nativeRefYear = nativeGetter(ctor, 'referenceISOYear');
            defineGetter(proto, 'referenceISOYear', function () {
                var st = store.get(this);
                if (st && st.refDays !== undefined)
                    return daysToIso(st.refDays).year;
                return nativeRefYear ? nativeRefYear.call(this) : 1972;
            });
            /* era/eraYear are undefined for PlainMonthDay */
            defineGetter(proto, 'era', function () { return undefined; });
            defineGetter(proto, 'eraYear', function () { return undefined; });
        }
    }
    function checkCalendarMatch(cal, otherCal) {
        if (cal !== otherCal)
            throw new RangeError('calendar mismatch: ' + cal + ' vs ' + otherCal);
    }
    /* shared add/subtract/until/since/equals/with for PlainDate & PlainDateTime */
    function patchPlainDateLike(ctor, kind) {
        var proto = ctor.prototype;
        var isDateTime = kind === 'PlainDateTime';
        var make = function (days, time, cal) {
            return isDateTime ? makePlainDateTime(days, time, cal) : makePlainDate(days, cal);
        };
        defineMethod(proto, 'with', function (fields, options) {
            var cal = calOf(this);
            if (cal === 'iso8601') return callWithNative(this, kind, fields,
                isDateTime ? ['day','hour','microsecond','millisecond','minute',
                    'month','monthCode','nanosecond','second','year']
                           : ['day','month','monthCode','year'], options);
            fields = withFieldsArg(fields);
            var overflow = getOverflow(options);
            var days = withFields(cal, isoDaysOf(this), fields, overflow, 'date');
            var time = timeFieldsOf(this);
            if (isDateTime && fields && typeof fields === 'object') {
                ['hour','minute','second','millisecond','microsecond','nanosecond'].forEach(function (k) {
                    if (fields[k] !== undefined) time[k] = toIntegerOrInfinity(fields[k], k);
                });
                /* validate/constrain time via native */
                var tmp = makePlainDateTime(days, time, 'iso8601');
                if (overflow === 'reject') {
                    var tf = timeFieldsOf(tmp);
                    ['hour','minute','second'].forEach(function (k) {
                        if (time[k] !== tf[k]) throw new RangeError(k + ' value out of range');
                    });
                }
                time = timeFieldsOf(tmp);
            }
            return make(days, time, cal);
        }, 1);
        ['weekOfYear', 'yearOfWeek'].forEach(function (name) {
            defineGetter(proto, name, function () {
                if (calOf(this) !== 'iso8601') return undefined;
                var days = isoDaysOf(this);
                var dow = mod(days + 3, 7) + 1; /* Mon=1..Sun=7 */
                var thursday = days + (4 - dow);
                var isoYear = daysToIso(thursday).year;
                var jan1 = isoToDays(isoYear, 1, 1);
                var jan1Dow = mod(jan1 + 3, 7) + 1;
                var firstThursday = jan1 + mod(4 - jan1Dow, 7);
                var week = Math.floor((thursday - firstThursday) / 7) + 1;
                return name === 'weekOfYear' ? week : isoYear;
            });
        });
        defineMethod(proto, 'withCalendar', function (calendar) {
            var cal = calendarFromValue(calendar);
            if (cal === undefined) throw new TypeError('calendar is required');
            return make(isoDaysOf(this), timeFieldsOf(this), cal);
        }, 1);
        var addImpl = function (duration, options, sign) {
            var cal = calOf(this);
            var dur = parseDuration(duration);
            if (sign < 0) dur = negateDur(dur);
            if (cal === 'iso8601') {
                return nativeMethod(kind, 'add').call(this, durToTemporal(dur), options);
            }
            var overflow = getOverflow(options);
            var days = calAdd(cal, isoDaysOf(this), dur, overflow);
            var time = timeFieldsOf(this);
            if (dur.hours || dur.minutes || dur.seconds || dur.milliseconds ||
                dur.microseconds || dur.nanoseconds) {
                var base = makePlainDateTime(days, time, 'iso8601');
                var shifted = nativeMethod('PlainDateTime', 'add').call(base, durToTemporal({
                    hours: dur.hours, minutes: dur.minutes, seconds: dur.seconds,
                    milliseconds: dur.milliseconds, microseconds: dur.microseconds,
                    nanoseconds: dur.nanoseconds
                }));
                return make(isoDaysOf(shifted), timeFieldsOf(shifted), cal);
            }
            return make(days, time, cal);
        };
        defineMethod(proto, 'add', function (d, o) { return addImpl.call(this, d, o, 1); }, 1);
        defineMethod(proto, 'subtract', function (d, o) { return addImpl.call(this, d, o, -1); }, 1);
        var untilImpl = function (other, options, sign) {
            var cal = calOf(this);
            if (cal === 'iso8601' && !otherIsNonIso(other))
                return nativeMethod(kind, sign > 0 ? 'until' : 'since')
                    .call(this, isoOtherArg(other, isDateTime ? DATETIME_NAMES : DATE_NAMES), options);
            var parsed = parseDateLike(other, 'constrain');
            checkCalendarMatch(cal, parsed.cal);
            var largest = getLargestUnit(options, isDateTime ? 'hour' : 'day',
                ['year','month','week','day','hour','minute','second',
                 'millisecond','microsecond','nanosecond']);
            if (!isDateTime && ['hour','minute','second','millisecond','microsecond','nanosecond'].indexOf(largest) >= 0)
                throw new RangeError('largestUnit must be year, month, week or day');
            if (isDateTime && ['hour','minute','second','millisecond','microsecond','nanosecond'].indexOf(largest) >= 0) {
                if (cal === 'iso8601')
                    return nativeMethod(kind, sign > 0 ? 'until' : 'since').call(this, other, options);
                /* exact time difference via native on ISO counterparts */
                var a = makePlainDateTime(isoDaysOf(this), timeFieldsOf(this), 'iso8601');
                var b = makePlainDateTime(parsed.days, parsed.time, 'iso8601');
                return nativeMethod('PlainDateTime', sign > 0 ? 'until' : 'since')
                    .call(a, b, options);
            }
            var dur;
            if (isDateTime) {
                dur = dateTimeUntil(cal, isoDaysOf(this), timeFieldsOf(this), parsed.days, parsed.time, largest);
                if (sign < 0) dur = negateDur(dur);
            } else {
                dur = calUntil(cal, isoDaysOf(this), parsed.days, largest);
                if (sign < 0) dur = negateDur(dur);
            }
            return durToTemporal(dur);
        };
        defineMethod(proto, 'until', function (o, opt) { return untilImpl.call(this, o, opt, 1); }, 1);
        defineMethod(proto, 'since', function (o, opt) { return untilImpl.call(this, o, opt, -1); }, 1);
        defineMethod(proto, 'equals', function (other) {
            var cal = calOf(this);
            var bagCal = cal === 'iso8601' && !otherIsNonIso(other)
                ? bagCalendarId(other) : null;
            if (cal === 'iso8601' && !otherIsNonIso(other) &&
                (bagCal === null || bagCal === 'iso8601'))
                return nativeMethod(kind, 'equals').call(this, isoOtherArg(other, isDateTime ? DATETIME_NAMES : DATE_NAMES));
            var parsed = parseDateLike(other, 'constrain');
            if (cal !== parsed.cal) return false;
            if (isoDaysOf(this) !== parsed.days) return false;
            if (isDateTime) {
                var a = timeFieldsOf(this), b = parsed.time;
                return a.hour === b.hour && a.minute === b.minute && a.second === b.second &&
                    a.millisecond === b.millisecond && a.microsecond === b.microsecond &&
                    a.nanosecond === b.nanosecond;
            }
            return true;
        }, 1);
        defineMethod(proto, 'toString', function (options) {
            var cal = calOf(this);
            if (cal === 'iso8601') {
                if (isDateTime && options !== undefined &&
                    isObjLike(options))
                    options = readOptionsInOrder(options,
                        [['calendarName','string'],['fractionalSecondDigits','frac'],
                         ['roundingMode','string'],['smallestUnit','string']]);
                return nativeMethod(kind, 'toString').call(this, options);
            }
            var opt = calendarNameOption(options);
            var opts = Object.create(null);
            if (options && typeof options === 'object') {
                Object.keys(options).forEach(function (k) { opts[k] = options[k]; });
            }
            opts.calendarName = 'never';
            var s = nativeMethod(kind, 'toString').call(this, opts);
            return s + annotation(cal, opt);
        }, 0);
        defineMethod(proto, 'toJSON', function () {
            return proto.toString.call(this);
        }, 0);
        defineMethod(proto, 'toLocaleString', function (locales, options) {
            return formatTemporal(this, locales, options, kind);
        }, 0);
    }

    patchDateGetters(NPD, 'PlainDate');
    patchDateGetters(NPDT, 'PlainDateTime');
    patchDateGetters(NPYM, 'PlainYearMonth');
    patchDateGetters(NPMD, 'PlainMonthDay');
    patchDateGetters(NZDT, 'ZonedDateTime');
    patchPlainDateLike(NPD, 'PlainDate');
    patchPlainDateLike(NPDT, 'PlainDateTime');

    /* PlainDate conversions */
    defineMethod(NPD.prototype, 'toPlainDateTime', function (time) {
        var cal = calOf(this);
        if (typeof time === 'string') time = stripCalendarAnnotation(time);
        var t = time === undefined ? NPT.from('00:00') : NPT.from(sanitizeTimeBag(time));
        var tf = { hour: t.hour, minute: t.minute, second: t.second,
                   millisecond: t.millisecond, microsecond: t.microsecond, nanosecond: t.nanosecond };
        return makePlainDateTime(isoDaysOf(this), tf, cal);
    }, 0);
    defineMethod(NPD.prototype, 'toPlainYearMonth', function () {
        var cal = calOf(this), days = isoDaysOf(this);
        var f = calFields(cal, days);
        var first = calDaysFromFields(cal, { year: f.year, month: f.month, day: 1 }, 'constrain');
        return makeYearMonth(first, cal);
    }, 0);
    defineMethod(NPD.prototype, 'toPlainMonthDay', function () {
        var cal = calOf(this);
        var f = calFields(cal, isoDaysOf(this));
        return makeMonthDay(monthDayReferenceDays(cal, f.monthCode, f.day,
            'constrain'), cal);
    }, 0);
    defineMethod(NPD.prototype, 'toZonedDateTime', function (arg) {
        var cal = calOf(this);
        if (typeof arg === 'string') arg = tzFromValue(arg);
        else if (arg !== null && typeof arg === 'object' && !isTemporalDate(arg)) {
            var tzVal = arg.timeZone;
            var ptVal = arg.plainTime;
            arg = { timeZone: tzFromValue(tzVal) };
            if (ptVal !== undefined)
                arg.plainTime = typeof ptVal === 'string'
                    ? stripCalendarAnnotation(validatePlainTimeString(ptVal))
                    : sanitizeTimeBag(ptVal);
        }
        var result = nativeMethod('PlainDate', 'toZonedDateTime').call(this, arg);
        return tag(result, cal);
    }, 1);
    /* PlainDateTime conversions */
    defineMethod(NPDT.prototype, 'toPlainDate', function () {
        return makePlainDate(isoDaysOf(this), calOf(this));
    }, 0);
    defineMethod(NPDT.prototype, 'withPlainTime', function (time) {
        if (typeof time === 'string') time = stripCalendarAnnotation(time);
        var t = time === undefined ? NPT.from('00:00') : NPT.from(sanitizeTimeBag(time));
        var tf = { hour: t.hour, minute: t.minute, second: t.second,
                   millisecond: t.millisecond, microsecond: t.microsecond, nanosecond: t.nanosecond };
        return makePlainDateTime(isoDaysOf(this), tf, calOf(this));
    }, 0);
    defineMethod(NPDT.prototype, 'toZonedDateTime', function (tz, options) {
        var result = nativeMethod('PlainDateTime', 'toZonedDateTime').call(this, tzFromValue(tz), options);
        return tag(result, calOf(this));
    }, 1);
    defineMethod(NPDT.prototype, 'round', function (options) {
        if (options !== undefined && isObjLike(options))
            options = readOptionsInOrder(options,
                [['roundingIncrement','number'],['roundingMode','string'],
                 ['smallestUnit','string']]);
        var result = nativeMethod('PlainDateTime', 'round').call(this, options);
        return tag(result, calOf(this));
    }, 1);

    /* PlainYearMonth */
    (function () {
        var proto = NPYM.prototype;
        defineMethod(proto, 'with', function (fields, options) {
            var cal = calOf(this);
            if (cal === 'iso8601') return callWithNative(this, 'PlainYearMonth',
                fields, ['month','monthCode','year'], options);
            fields = withFieldsArg(fields);
            var days = withFields(cal, isoDaysOf(this), fields, getOverflow(options), 'yearmonth');
            return makeYearMonth(days, cal);
        }, 1);
        var addImpl = function (duration, options, sign) {
            var cal = calOf(this);
            var dur = parseDuration(duration);
            if (sign < 0) dur = negateDur(dur);
            if (cal === 'iso8601')
                return nativeMethod('PlainYearMonth', 'add').call(this, durToTemporal(dur), options);
            var days = calAdd(cal, isoDaysOf(this),
                { years: dur.years, months: dur.months }, getOverflow(options));
            var f = calFields(cal, days);
            var first = calDaysFromFields(cal, { year: f.year, month: f.month, day: 1 }, 'constrain');
            return makeYearMonth(first, cal);
        };
        defineMethod(proto, 'add', function (d, o) { return addImpl.call(this, d, o, 1); }, 1);
        defineMethod(proto, 'subtract', function (d, o) { return addImpl.call(this, d, o, -1); }, 1);
        var untilImpl = function (other, options, sign) {
            var cal = calOf(this);
            if (cal === 'iso8601' && !otherIsNonIso(other))
                return nativeMethod('PlainYearMonth', sign > 0 ? 'until' : 'since')
                    .call(this, isoOtherArg(other, ['month','monthCode','year']), options);
            var parsed = parseDateLike(other, 'constrain');
            checkCalendarMatch(cal, parsed.cal);
            var largest = getLargestUnit(options, 'month', ['year', 'month']);
            var dur = calUntil(cal, isoDaysOf(this), parsed.days, largest);
            if (sign < 0) dur = negateDur(dur);
            return durToTemporal(dur);
        };
        defineMethod(proto, 'until', function (o, opt) { return untilImpl.call(this, o, opt, 1); }, 1);
        defineMethod(proto, 'since', function (o, opt) { return untilImpl.call(this, o, opt, -1); }, 1);
        defineMethod(proto, 'equals', function (other) {
            if (other instanceof NPYM && calOf(this) === 'iso8601' && calOf(other) === 'iso8601')
                return nativeMethod('PlainYearMonth', 'equals').call(this, other);
            if (calOf(this) === 'iso8601' && !otherIsNonIso(other))
                return nativeMethod('PlainYearMonth', 'equals').call(this, isoOtherArg(other, ['month','monthCode','year']));
            var parsed = parseDateLike(other, 'constrain');
            if (calOf(this) !== parsed.cal) return false;
            var a = calFields(calOf(this), isoDaysOf(this));
            var b = calFields(parsed.cal, parsed.days);
            var otherDay = (other instanceof NPYM) ? b.day : 1;
            return a.year === b.year && a.monthCode === b.monthCode &&
                a.day === otherDay;
        }, 1);
        defineMethod(proto, 'toPlainDate', function (fields) {
            var cal = calOf(this);
            if (fields === null || typeof fields !== 'object')
                throw new TypeError('fields must be an object');
            var dayVal = fields.day;
            if (dayVal === undefined) throw new TypeError('day is required');
            var f = calFields(cal, isoDaysOf(this));
            var days = calDaysFromFields(cal,
                { year: f.year, monthCode: f.monthCode, day: toIntegerOrInfinity(dayVal, 'day') },
                'constrain');
            return makePlainDate(days, cal);
        }, 1);
        defineMethod(proto, 'toString', function (options) {
            var cal = calOf(this), opt = calendarNameOption(options);
            if (cal === 'iso8601' && (opt === 'auto' || opt === 'never'))
                return nativeMethod('PlainYearMonth', 'toString').call(this, { calendarName: opt });
            return isoDateString(isoDaysOf(this)) + annotation(cal, opt === 'auto' ? 'always' : opt);
        }, 0);
        defineMethod(proto, 'toJSON', function () { return proto.toString.call(this); }, 0);
        defineMethod(proto, 'toLocaleString', function (locales, options) {
            return formatTemporal(this, locales, options, 'PlainYearMonth');
        }, 0);
    })();

    /* PlainMonthDay */
    (function () {
        var proto = NPMD.prototype;
        defineMethod(proto, 'with', function (fields, options) {
            var cal = calOf(this);
            if (cal === 'iso8601') return callWithNative(this, 'PlainMonthDay',
                fields, ['day','month','monthCode','year'], options);
            fields = withFieldsArg(fields);
            var overflow = getOverflow(options);
            if (fields === null || typeof fields !== 'object')
                throw new TypeError('fields must be an object');
            if (fields.month !== undefined && fields.monthCode === undefined)
                throw new TypeError(
                    'monthCode is required when month is present for a non-iso8601 PlainMonthDay');
            var cur = calFields(cal, isoDaysOf(this));
            var monthCode = fields.monthCode !== undefined ? readField(fields, 'monthCode') : cur.monthCode;
            var day = fields.day !== undefined ? readField(fields, 'day') : cur.day;
            if (fields.month !== undefined || fields.year !== undefined ||
                fields.era !== undefined || fields.eraYear !== undefined) {
                var f = {
                    year: readField(fields, 'year'), era: readField(fields, 'era'),
                    eraYear: readField(fields, 'eraYear'),
                    month: readField(fields, 'month'),
                    monthCode: fields.month === undefined ? monthCode : undefined,
                    day: day
                };
                if (f.year === undefined && f.era === undefined) f.year = cur.year;
                return makeMonthDay(calDaysFromFields(cal, f, overflow), cal);
            }
            return makeMonthDay(monthDayReferenceDays(cal, monthCode, day, overflow), cal);
        }, 1);
        defineMethod(proto, 'equals', function (other) {
            if (typeof other === 'string') validateMonthDayString(other);
            if (other instanceof NPMD && calOf(this) === 'iso8601' && calOf(other) === 'iso8601')
                return nativeMethod('PlainMonthDay', 'equals').call(this, other);
            if (calOf(this) === 'iso8601' && !otherIsNonIso(other))
                return nativeMethod('PlainMonthDay', 'equals').call(this, isoOtherArg(other, DATE_NAMES));
            if (other !== null && typeof other === 'object' &&
                !isTemporalDate(other) && other.year === undefined &&
                other.era === undefined && other.monthCode !== undefined) {
                var bagCal = calendarFromValue(other.calendar) || 'iso8601';
                if (calOf(this) !== bagCal) return false;
                var cur = calFields(calOf(this), isoDaysOf(this));
                return cur.monthCode === readField(other, 'monthCode') &&
                    cur.day === readField(other, 'day');
            }
            var parsed = parseDateLike(other, 'constrain');
            if (calOf(this) !== parsed.cal) return false;
            var a = calFields(calOf(this), isoDaysOf(this));
            var b = calFields(parsed.cal, parsed.days);
            return a.monthCode === b.monthCode && a.day === b.day &&
                (!(other instanceof NPMD) || a.year === b.year);
        }, 1);
        defineMethod(proto, 'toPlainDate', function (fields) {
            var cal = calOf(this);
            if (fields === null || typeof fields !== 'object')
                throw new TypeError('fields must be an object');
            var cur = calFields(cal, isoDaysOf(this));
            var yearVal = readField(fields, 'year');
            var f = {
                year: yearVal,
                era: yearVal === undefined ? readField(fields, 'era') : undefined,
                eraYear: yearVal === undefined ? readField(fields, 'eraYear') : undefined,
                monthCode: cur.monthCode, day: cur.day
            };
            if (f.year === undefined && f.era === undefined)
                throw new TypeError('year (or era and eraYear) are required');
            return makePlainDate(calDaysFromFields(cal, f, 'constrain'), cal);
        }, 1);
        defineMethod(proto, 'toString', function (options) {
            var cal = calOf(this), opt = calendarNameOption(options);
            if (cal === 'iso8601' && (opt === 'auto' || opt === 'never'))
                return nativeMethod('PlainMonthDay', 'toString').call(this, { calendarName: opt });
            return isoDateString(isoDaysOf(this)) + annotation(cal, opt === 'auto' ? 'always' : opt);
        }, 0);
        defineMethod(proto, 'toJSON', function () { return proto.toString.call(this); }, 0);
        defineMethod(proto, 'toLocaleString', function (locales, options) {
            return formatTemporal(this, locales, options, 'PlainMonthDay');
        }, 0);
    })();
    /* Find a reference date carrying monthCode/day, preferring ISO year 1972
       (searching outward), like the spec's reference-year tables. */
    function monthDayReferenceDays(cal, monthCode, day, overflow) {
        if (!validMonthCode(cal, parseMonthCode(monthCode)))
            throw new RangeError('invalid monthCode ' + monthCode + ' for calendar ' + cal);
        if (cal === 'chinese' || cal === 'dangi') {
            var pc = parseMonthCode(monthCode);
            var regular30 = cal === 'dangi'
                ? [1970,1972,1968,1970,1972,1971,1972,1971,1972,1972,1970,1972]
                : [1970,1972,1966,1970,1972,1971,1972,1971,1972,1972,1970,1972];
            var leapRef = { M02L:1947, M03L:1966, M04L:1963, M05L:1971, M06L:1960,
                            M07L:1968, M08L:1957, M09L:2014, M10L:1984, M11L:2033 };
            var leap30Ref = { M03L:1955, M04L:1944, M05L:1952, M06L:1941, M07L:1938 };
            var refYear, useCode = monthCode, useDay = day;
            if (!pc.leap) {
                if (day > 30) {
                    if (overflow === 'reject') throw new RangeError('day ' + day + ' does not exist in ' + monthCode);
                    useDay = 30;
                }
                refYear = useDay === 30 ? regular30[pc.num - 1] : 1972;
            } else if (leap30Ref[monthCode] && day >= 30) {
                if (day > 30 && overflow === 'reject') throw new RangeError('day ' + day + ' does not exist in ' + monthCode);
                useDay = 30; refYear = leap30Ref[monthCode];
            } else if (leapRef[monthCode] && day <= 29) {
                refYear = monthCode === 'M11L' && day === 29 ? 2034 : leapRef[monthCode];
            } else {
                if (overflow === 'reject')
                    throw new RangeError('monthCode ' + monthCode + ' day ' + day + ' does not exist in ' + cal);
                useCode = monthCodeOf(pc.num);
                useDay = Math.min(day, 30);
                refYear = useDay === 30 ? regular30[pc.num - 1] : 1972;
            }
            /* find calendar year whose date falls in refYear (ISO) */
            var approx = calFields(cal, isoToDays(refYear, 6, 1)).year;
            for (var dy = -3; dy <= 3; dy++) {
                var yy = approx + dy;
                var mm = CAL[cal].months(yy), found = false;
                for (var i = 0; i < mm.length; i++) if (mm[i][0] === useCode) found = true;
                if (!found) continue;
                var dd = calDaysFromFields(cal, { year: yy, monthCode: useCode, day: useDay }, 'constrain');
                if (daysToIso(dd).year === refYear) return dd;
            }
            /* fall through to generic search */
        }
        var approxYear = calFields(cal, isoToDays(1972, 6, 1)).year;
        var best = null, bestCat = Infinity;
        for (var dy2 = -120; dy2 <= 80; dy2++) {
            var y = approxYear + dy2;
            var months = CAL[cal].months(y), idx = -1;
            for (var i2 = 0; i2 < months.length; i2++) if (months[i2][0] === monthCode) idx = i2;
            if (idx < 0) continue;
            if (day > months[idx][1]) continue;
            var days = calDaysFromFields(cal, { year: y, monthCode: monthCode, day: day }, 'constrain');
            var isoYear = daysToIso(days).year;
            /* Prefer a date in ISO 1972 (the latest one if the month-day
               occurs twice that year), then the latest before 1972,
               then the earliest after. */
            var cat = isoYear === 1972 ? 0 : (isoYear < 1972 ? 1 : 2);
            if (cat < bestCat ||
                (cat === bestCat && cat < 2 && days > best) ||
                (cat === bestCat && cat === 2 && days < best)) {
                bestCat = cat; best = days;
            }
        }
        if (best === null) {
            if (overflow === 'reject')
                throw new RangeError('monthCode ' + monthCode + ' day ' + day + ' does not exist in ' + cal);
            if (day > 1) return monthDayReferenceDays(cal, monthCode, day - 1, overflow);
            var pc2 = parseMonthCode(monthCode);
            var fallback = cal === 'hebrew' && monthCode === 'M05L' ? 'M06' : monthCodeOf(pc2.num);
            if (fallback !== monthCode) return monthDayReferenceDays(cal, fallback, day, overflow);
            throw new RangeError('monthCode ' + monthCode + ' does not exist in ' + cal);
        }
        return best;
    }

    /* ZonedDateTime */
    (function () {
        var proto = NZDT.prototype;
        function retag(result, cal) { return tag(result, cal); }
        ['weekOfYear', 'yearOfWeek'].forEach(function (name) {
            defineGetter(proto, name, function () {
                if (calOf(this) !== 'iso8601') return undefined;
                var days = isoDaysOf(this);
                var dow = mod(days + 3, 7) + 1;
                var thursday = days + (4 - dow);
                var isoYear = daysToIso(thursday).year;
                var jan1 = isoToDays(isoYear, 1, 1);
                var jan1Dow = mod(jan1 + 3, 7) + 1;
                var firstThursday = jan1 + mod(4 - jan1Dow, 7);
                var week = Math.floor((thursday - firstThursday) / 7) + 1;
                return name === 'weekOfYear' ? week : isoYear;
            });
        });
        defineMethod(proto, 'withCalendar', function (calendar) {
            var cal = calendarFromValue(calendar);
            if (cal === undefined) throw new TypeError('calendar is required');
            var result = nativeMethod('ZonedDateTime', 'withCalendar').call(this, 'iso8601');
            return retag(result, cal);
        }, 1);
        defineMethod(proto, 'withTimeZone', function (tz) {
            return retag(nativeMethod('ZonedDateTime', 'withTimeZone').call(this, tzFromValue(tz)), calOf(this));
        }, 1);
        defineMethod(proto, 'withPlainTime', function (time) {
            if (typeof time === 'string')
                time = stripCalendarAnnotation(validatePlainTimeString(time));
            else time = sanitizeTimeBag(time);
            return retag(nativeMethod('ZonedDateTime', 'withPlainTime').call(this, time), calOf(this));
        }, 0);
        defineMethod(proto, 'startOfDay', function () {
            return retag(nativeMethod('ZonedDateTime', 'startOfDay').call(this), calOf(this));
        }, 0);
        defineMethod(proto, 'round', function (options) {
            if (options !== undefined && isObjLike(options))
                options = readOptionsInOrder(options,
                    [['roundingIncrement','number'],['roundingMode','string'],
                     ['smallestUnit','string']]);
            return retag(nativeMethod('ZonedDateTime', 'round').call(this, options), calOf(this));
        }, 1);
        defineMethod(proto, 'getTimeZoneTransition', function (direction) {
            var r = nativeMethod('ZonedDateTime', 'getTimeZoneTransition').call(this, direction);
            return r === null ? null : retag(r, calOf(this));
        }, 1);
        defineMethod(proto, 'toPlainDate', function () {
            return makePlainDate(isoDaysOf(this), calOf(this));
        }, 0);
        defineMethod(proto, 'toPlainDateTime', function () {
            return makePlainDateTime(isoDaysOf(this), timeFieldsOf(this), calOf(this));
        }, 0);
        defineMethod(proto, 'with', function (fields, options) {
            var cal = calOf(this);
            if (cal === 'iso8601') {
                var sf = sanitizeWithFields(fields,
                    ['day','hour','microsecond','millisecond','minute','month',
                     'monthCode','nanosecond','offset','second','year']);
                if (!sf) return nativeMethod('ZonedDateTime', 'with').call(this, fields, options);
                if (!sf.any) throw new TypeError('with() fields must not be empty');
                if (options !== undefined &&
                    !isObjLike(options)) {
                    nativeMethod('ZonedDateTime', 'with').call(this, sf.bag, undefined);
                    throw new TypeError('options must be an object');
                }
                var zopts = readOptionsInOrder(options,
                    [['disambiguation','string'],['offset','string'],['overflow','string']]);
                return nativeMethod('ZonedDateTime', 'with').call(this, sf.bag, zopts);
            }
            fields = withFieldsArg(fields);
            var overflow = getOverflow(options);
            var days = withFields(cal, isoDaysOf(this), fields, overflow, 'date');
            var time = timeFieldsOf(this);
            if (fields && typeof fields === 'object') {
                ['hour','minute','second','millisecond','microsecond','nanosecond'].forEach(function (k) {
                    if (fields[k] !== undefined) time[k] = toIntegerOrInfinity(fields[k], k);
                });
            }
            var iso = daysToIso(days);
            var tz = isoGetters.ZonedDateTime.timeZoneId.call(this);
            var str = isoDateString(days) + 'T' + pad2(time.hour) + ':' + pad2(time.minute) +
                ':' + pad2(time.second) + '[' + tz + ']';
            var result = NZDT.from(str, options);
            /* sub-second fields */
            if (time.millisecond || time.microsecond || time.nanosecond) {
                result = nativeMethod('ZonedDateTime', 'with').call(result, {
                    millisecond: time.millisecond, microsecond: time.microsecond,
                    nanosecond: time.nanosecond
                }, options);
            }
            return retag(result, cal);
        }, 1);
        var addImpl = function (duration, options, sign) {
            var cal = calOf(this);
            var dur = parseDuration(duration);
            if (sign < 0) dur = negateDur(dur);
            if (cal === 'iso8601')
                return nativeMethod('ZonedDateTime', 'add').call(this, durToTemporal(dur), options);
            var overflow = getOverflow(options);
            var result = this;
            if (dur.years || dur.months || dur.weeks || dur.days) {
                var days = calAdd(cal, isoDaysOf(this), dur, overflow);
                var time = timeFieldsOf(this);
                var tz = isoGetters.ZonedDateTime.timeZoneId.call(this);
                var str = isoDateString(days) + 'T' + pad2(time.hour) + ':' + pad2(time.minute) +
                    ':' + pad2(time.second) + '[' + tz + ']';
                result = NZDT.from(str, options);
                if (time.millisecond || time.microsecond || time.nanosecond) {
                    result = nativeMethod('ZonedDateTime', 'with').call(result, {
                        millisecond: time.millisecond, microsecond: time.microsecond,
                        nanosecond: time.nanosecond
                    }, options);
                }
            }
            if (dur.hours || dur.minutes || dur.seconds || dur.milliseconds ||
                dur.microseconds || dur.nanoseconds) {
                result = nativeMethod('ZonedDateTime', 'add').call(result, durToTemporal({
                    hours: dur.hours, minutes: dur.minutes, seconds: dur.seconds,
                    milliseconds: dur.milliseconds, microseconds: dur.microseconds,
                    nanoseconds: dur.nanoseconds
                }), options);
            }
            return retag(result === this
                ? nativeMethod('ZonedDateTime', 'withCalendar').call(this, 'iso8601') : result, cal);
        };
        defineMethod(proto, 'add', function (d, o) { return addImpl.call(this, d, o, 1); }, 1);
        defineMethod(proto, 'subtract', function (d, o) { return addImpl.call(this, d, o, -1); }, 1);
        var untilImpl = function (other, options, sign) {
            var cal = calOf(this);
            if (cal === 'iso8601' && other !== null &&
                typeof other === 'object' && !isTemporalDate(other)) {
                var zbag = sanitizeBagNames(other, ZONED_NAMES);
                if (zbag)
                    return nativeMethod('ZonedDateTime',
                        sign > 0 ? 'until' : 'since').call(this, zbag, options);
            } else if (cal === 'iso8601' && !otherIsNonIso(other)) {
                return nativeMethod('ZonedDateTime', sign > 0 ? 'until' : 'since')
                    .call(this, other instanceof NZDT ? other :
                          isoOtherArg(other, ZONED_NAMES), options);
            }
            var parsed = parseDateLike(other, 'constrain', true);
            checkCalendarMatch(cal, parsed.cal);
            var largest = getLargestUnit(options, 'hour',
                ['year','month','week','day','hour','minute','second',
                 'millisecond','microsecond','nanosecond']);
            if (cal === 'iso8601' ||
                ['hour','minute','second','millisecond','microsecond','nanosecond'].indexOf(largest) >= 0) {
                var otherObj = other instanceof NZDT ? other
                    : typeof other === 'string'
                        ? NZDT.from(extractCalendarAnnotation(other).stripped)
                        : zonedFromBag(other, parsed);
                return nativeMethod('ZonedDateTime', sign > 0 ? 'until' : 'since')
                    .call(this, otherObj, options);
            }
            /* date-unit difference requires equal time zones */
            var otherTz = other instanceof NZDT ? other.timeZoneId
                : typeof other === 'string'
                    ? (extractCalendarAnnotation(other).stripped
                        .match(/\[([^\]]+)\]/) || [])[1]
                    : tzFromValue(other.timeZone);
            if (otherTz !== undefined &&
                !nativeMethod('ZonedDateTime', 'equals').call(
                    nativeMethod('ZonedDateTime', 'withTimeZone')
                        .call(this, otherTz), this))
                throw new RangeError(
                    'time zones must be equal for date-unit difference');
            var dur = dateTimeUntil(cal, isoDaysOf(this), timeFieldsOf(this), parsed.days, parsed.time, largest);
            if (sign < 0) dur = negateDur(dur);
            return durToTemporal(dur);
        };
        defineMethod(proto, 'until', function (o, opt) { return untilImpl.call(this, o, opt, 1); }, 1);
        defineMethod(proto, 'since', function (o, opt) { return untilImpl.call(this, o, opt, -1); }, 1);
        defineMethod(proto, 'equals', function (other) {
            if (other instanceof NZDT) {
                /* fast path: non-iso calendars are tagged in the store */
                var sa = store.get(this), sb = store.get(other);
                if (!sa && !sb)
                    return nativeMethod('ZonedDateTime', 'equals').call(this, other);
                if (calOf(this) !== calOf(other)) return false;
                return nativeMethod('ZonedDateTime', 'equals').call(this, other);
            }
            if (typeof other === 'string') {
                var ex = extractCalendarAnnotation(other);
                var oc = ex.calendar ? canonicalizeCalendar(ex.calendar, true) : 'iso8601';
                if (calOf(this) !== oc) return false;
                return nativeMethod('ZonedDateTime', 'equals').call(this, ex.stripped);
            }
            var zbag = sanitizeBagNames(other, ZONED_NAMES);
            if (zbag) {
                if (calOf(this) !== 'iso8601') return false;
                return nativeMethod('ZonedDateTime', 'equals')
                    .call(this, NZDT.from(zbag));
            }
            var parsed = parseDateLike(other, 'constrain', true);
            if (calOf(this) !== parsed.cal) return false;
            var otherObj = zonedFromBag(other, parsed);
            return nativeMethod('ZonedDateTime', 'equals').call(this, otherObj);
        }, 1);
        defineMethod(proto, 'toString', function (options) {
            var cal = calOf(this);
            if (cal === 'iso8601') {
                if (options !== undefined && options !== null &&
                    typeof options === 'object') {
                    options = readOptionsInOrder(options,
                        [['calendarName','string'],['fractionalSecondDigits','frac'],
                         ['offset','string'],['roundingMode','string'],
                         ['smallestUnit','string'],['timeZoneName','string']]);
                    if (options.calendarName !== undefined &&
                        ['auto','always','never','critical'].indexOf(options.calendarName) < 0)
                        throw new RangeError('invalid calendarName option');
                    if (options.timeZoneName !== undefined &&
                        ['auto','never','critical'].indexOf(options.timeZoneName) < 0)
                        throw new RangeError('invalid timeZoneName option');
                    if (options.offset !== undefined &&
                        ['auto','never'].indexOf(options.offset) < 0)
                        throw new RangeError('invalid offset option');
                }
                return nativeMethod('ZonedDateTime', 'toString').call(this, options);
            }
            var opt = calendarNameOption(options);
            var opts = Object.create(null);
            if (options && typeof options === 'object')
                Object.keys(options).forEach(function (k) { opts[k] = options[k]; });
            opts.calendarName = 'never';
            return nativeMethod('ZonedDateTime', 'toString').call(this, opts) + annotation(cal, opt);
        }, 0);
        defineMethod(proto, 'toJSON', function () { return proto.toString.call(this); }, 0);
        defineMethod(proto, 'toLocaleString', function (locales, options) {
            return formatTemporal(this, locales, options, 'ZonedDateTime');
        }, 0);
    })();

    /* Instant + PlainTime: calendar annotations in string arguments are
       ignored; timeZone may be an ISO date-time string. */
    (function () {
        var proto = NINST.prototype;
        var stripArg = function (v) {
            if (v instanceof NZDT) return new NINST(v.epochNanoseconds);
            if (typeof v === 'string') {
                validateTemporalString(v);
                return stripCalendarAnnotation(v);
            }
            return v;
        };
        ['equals', 'since', 'until'].forEach(function (name) {
            defineMethod(proto, name, function (other, options) {
                return nativeMethod('Instant', name).call(this, stripArg(other), options);
            }, 1);
        });
        defineMethod(proto, 'toString', function (options) {
            if (options === undefined || !isObjectLike(options))
                return nativeMethod('Instant', 'toString').call(this, options);
            /* Read in spec order, converting like the native getters, so
               no Proxy sits between the caller and native code. */
            var opts = {}, v;
            v = options.fractionalSecondDigits;
            if (v !== undefined) {
                if (typeof v === 'symbol')
                    throw new TypeError('fractionalSecondDigits must not be a symbol');
                opts.fractionalSecondDigits = typeof v === 'number' ? v : String(v);
            }
            v = options.roundingMode;
            if (v !== undefined) {
                if (typeof v === 'symbol')
                    throw new TypeError('roundingMode must not be a symbol');
                opts.roundingMode = String(v);
            }
            v = options.smallestUnit;
            if (v !== undefined) {
                if (typeof v === 'symbol')
                    throw new TypeError('smallestUnit must not be a symbol');
                opts.smallestUnit = String(v);
            }
            v = options.timeZone;
            if (v !== undefined) opts.timeZone = tzFromValue(v);
            return nativeMethod('Instant', 'toString').call(this, opts);
        }, 0);
        defineMethod(proto, 'toZonedDateTimeISO', function (tz) {
            return nativeMethod('Instant', 'toZonedDateTimeISO').call(this, tzFromValue(tz));
        }, 1);
        defineMethod(proto, 'toLocaleString', function (locales, options) {
            return formatTemporal(this, locales, options, 'Instant');
        }, 0);
        var nativeInstantFrom = NINST.from, nativeInstantCompare = NINST.compare;
        var statik = function (ctor, name, fn, len) {
            var orig = fn;
            var holder = { m() { return orig.apply(this, arguments); } };
            fn = holder.m;
            Object.defineProperty(fn, 'name', { value: name, configurable: true });
            Object.defineProperty(fn, 'length', { value: len, configurable: true });
            Object.defineProperty(ctor, name, {
                value: fn, writable: true, enumerable: false, configurable: true
            });
        };
        statik(NINST, 'from', function from(value) {
            return nativeInstantFrom(stripArg(value));
        }, 1);
        statik(NINST, 'compare', function compare(a, b) {
            return nativeInstantCompare(stripArg(a), stripArg(b));
        }, 2);
        var ptProto = NPT.prototype;
        ['equals', 'since', 'until'].forEach(function (name) {
            defineMethod(ptProto, name, function (other, options) {
                return nativeMethod('PlainTime', name).call(this, stripArg(other), options);
            }, 1);
        });
        var nativePtFrom = NPT.from, nativePtCompare = NPT.compare;
        var stripPtArg = function (v) {
            if (typeof v === 'string')
                return stripCalendarAnnotation(validatePlainTimeString(v));
            if (v instanceof NPT || v instanceof NPDT || v instanceof NZDT) {
                var g = isoGetters[kindOf(v)] || {};
                var tf = v instanceof NPT ? {
                    hour: nativeGetter(NPT, 'hour').call(v),
                    minute: nativeGetter(NPT, 'minute').call(v),
                    second: nativeGetter(NPT, 'second').call(v),
                    millisecond: nativeGetter(NPT, 'millisecond').call(v),
                    microsecond: nativeGetter(NPT, 'microsecond').call(v),
                    nanosecond: nativeGetter(NPT, 'nanosecond').call(v)
                } : timeFieldsOf(v);
                return isoTimeString(tf);
            }
            return v;
        };
        ['equals', 'since', 'until'].forEach(function (name) {
            defineMethod(ptProto, name, function (other, options) {
                var arg = stripPtArg(other);
                if (arg !== null && typeof arg === 'object' &&
                    !(arg instanceof NPT))
                    arg = sanitizeTimeBag(arg);
                if (name !== 'equals' && isObjLike(options)) {
                    options = readOptionsInOrder(options,
                        [['largestUnit','string'],['roundingIncrement','number'],
                         ['roundingMode','string'],['smallestUnit','string']]);
                    var unitRank = { hour: 0, hours: 0, minute: 1, minutes: 1,
                        second: 2, seconds: 2, millisecond: 3, milliseconds: 3,
                        microsecond: 4, microseconds: 4,
                        nanosecond: 5, nanoseconds: 5 };
                    if (options.largestUnit !== undefined &&
                        options.smallestUnit !== undefined &&
                        unitRank[options.smallestUnit] !== undefined &&
                        unitRank[options.largestUnit] !== undefined &&
                        unitRank[options.smallestUnit] < unitRank[options.largestUnit])
                        throw new RangeError(
                            'smallestUnit must be smaller than largestUnit');
                }
                return nativeMethod('PlainTime', name).call(this, arg, options);
            }, 1);
        });
        defineMethod(ptProto, 'with', function (fields, options) {
            return callWithNative(this, 'PlainTime', fields,
                ['hour','microsecond','millisecond','minute','nanosecond','second'],
                options);
        }, 1);
        defineMethod(ptProto, 'toString', function (options) {
            if (options !== undefined && isObjLike(options))
                options = readOptionsInOrder(options,
                    [['fractionalSecondDigits','frac'],['roundingMode','string'],
                     ['smallestUnit','string']]);
            return nativeMethod('PlainTime', 'toString').call(this, options);
        }, 0);
        defineMethod(ptProto, 'round', function (options) {
            if (options !== undefined && isObjLike(options))
                options = readOptionsInOrder(options,
                    [['roundingIncrement','number'],['roundingMode','string'],
                     ['smallestUnit','string']]);
            return nativeMethod('PlainTime', 'round').call(this, options);
        }, 1);
        defineMethod(NINST.prototype, 'round', function (options) {
            if (options !== undefined && isObjLike(options))
                options = readOptionsInOrder(options,
                    [['roundingIncrement','number'],['roundingMode','string'],
                     ['smallestUnit','string']]);
            return nativeMethod('Instant', 'round').call(this, options);
        }, 1);
        statik(NPT, 'from', function from(value, options) {
            if (typeof value !== 'string' &&
                (value === null || typeof value !== 'object'))
                throw new TypeError('invalid Temporal value');
            if (typeof value === 'string') {
                var stripped = stripPtArg(value);
                nativePtFrom(stripped);
                var optsS = readFromOptions(options, [['overflow','string']]);
                return nativePtFrom(stripped, optsS);
            }
            if (value instanceof NPT || value instanceof NPDT || value instanceof NZDT) {
                var optsI = readFromOptions(options, [['overflow','string']]);
                return nativePtFrom(stripPtArg(value), optsI);
            }
            var bagPT = sanitizeTimeBag(value);
            var opts = readFromOptions(options, [['overflow','string']]);
            return nativePtFrom(bagPT, opts);
        }, 1);
        statik(NPT, 'compare', function compare(a, b) {
            return nativePtCompare(stripPtArg(a), stripPtArg(b));
        }, 2);
    })();

    /* Duration total/round/compare with non-iso relativeTo */
    (function () {
        var proto = NDUR.prototype;
        function processRelative(relValue) {
            if (relValue === undefined) return { cal: 'iso8601', bag: undefined };
            var relBag = relValue;
            if (relValue !== null && typeof relValue === 'object' &&
                !isTemporalDate(relValue)) {
                relBag = {};
                var calVal = relValue.calendar;
                var calId = calVal === undefined ? 'iso8601'
                    : calendarFromValue(calVal);
                var names = ['calendar','day','era','eraYear','hour','microsecond',
                 'millisecond','minute','month','monthCode','nanosecond',
                 'offset','second','timeZone','year'];
                if (!ERA_NAMES[calId])
                    names = names.filter(function (n) {
                        return n !== 'era' && n !== 'eraYear';
                    });
                names.forEach(function (n) {
                    var v = n === 'calendar' ? calVal
                        : n === 'timeZone' ? relValue[n] : readField(relValue, n);
                    if (n === 'offset' && v !== undefined)
                        validateUtcOffsetString(v);
                    if (v !== undefined) relBag[n] = v;
                });
                if (relBag.calendar !== undefined)
                    calendarFromValue(relBag.calendar);
            }
            var parsed = parseDateLike(relBag, 'constrain');
            if (isTemporalDate(relValue) && parsed.cal === 'iso8601') {
                /* Native code parses the object itself, preserving the
                   exact epoch instant of a ZonedDateTime at the limits. */
                parsed.bag = relValue;
            } else if (isTemporalDate(relValue)) {
                var iso = daysToIso(parsed.days);
                parsed.bag = { year: iso.year, month: iso.month, day: iso.day,
                    hour: parsed.time.hour, minute: parsed.time.minute,
                    second: parsed.time.second, millisecond: parsed.time.millisecond,
                    microsecond: parsed.time.microsecond,
                    nanosecond: parsed.time.nanosecond, calendar: 'iso8601' };
                if (parsed.kind === 'ZonedDateTime')
                    parsed.bag.timeZone = relValue.timeZoneId;
            } else {
                parsed.bag = bagWithTz(relBag);
            }
            /* A zoned relativeTo (ZonedDateTime, string with a time-zone
               annotation, or bag with timeZone) drives DST-aware
               balancing; converting it here also validates the offset. */
            parsed.zoned = null;
            if (relValue instanceof NZDT) {
                parsed.zoned = relValue;
            } else if (typeof relValue === 'string') {
                var anns = relValue.match(/\[([^\]]+)\]/g) || [];
                var hasTzAnn = anns.some(function (a) {
                    return !/^\[!?u-ca=/i.test(a);
                });
                if (hasTzAnn) parsed.zoned = T.ZonedDateTime.from(relValue);
            } else if (relBag !== null && typeof relBag === 'object' &&
                       relBag.timeZone !== undefined) {
                parsed.zoned = T.ZonedDateTime.from(relBag);
            }
            return parsed;
        }
        function singularUnit(u) {
            if (u === undefined) return undefined;
            return u.charAt(u.length - 1) === 's' ? u.slice(0, -1) : u;
        }
        var UNIT_RANK = { year: 0, month: 1, week: 2, day: 3, hour: 4,
            minute: 5, second: 6, millisecond: 7, microsecond: 8,
            nanosecond: 9 };
        function readDurationOptions(options, names) {
            if (!options || typeof options !== 'object') return null;
            var values = Object.create(null), rel = null;
            names.forEach(function (n) {
                var v = options[n];
                if (n === 'relativeTo') {
                    rel = processRelative(v);
                    values.relativeTo = rel.bag;
                } else if (v !== undefined) {
                    if (n === 'roundingIncrement') values[n] = +v;
                    else {
                        if (typeof v === 'symbol') throw new TypeError(n + ' must be a string');
                        values[n] = String(v);
                    }
                }
            });
            return { values: values, rel: rel };
        }
        defineMethod(proto, 'toString', function (options) {
            if (options !== undefined && isObjLike(options))
                options = readOptionsInOrder(options,
                    [['fractionalSecondDigits','frac'],['roundingMode','string'],
                     ['smallestUnit','string']]);
            return nativeMethod('Duration', 'toString').call(this, options);
        }, 0);
        function rationalToNumber(p, q) {
            if (p === 0n) return 0;
            var sign = 1;
            if (p < 0n) { sign = -1; p = -p; }
            var bl = function (x) { return x.toString(2).length; };
            var e = bl(p) - bl(q);
            /* scale so quotient has 54 bits */
            var shift = 54 - e;
            var num = shift >= 0 ? p << BigInt(shift) : p;
            var den = shift >= 0 ? q : q << BigInt(-shift);
            var quot = num / den, rem = num % den;
            /* quot in [2^53, 2^55); normalize to 53-bit mantissa */
            var excess = bl(quot) - 53;
            var mant = quot >> BigInt(excess);
            var dropped = quot - (mant << BigInt(excess));
            var half = 1n << BigInt(excess - 1);
            var cmp = dropped > half || (dropped === half && rem > 0n) ? 1
                : dropped === half ? 0 : -1;
            if (cmp > 0 || (cmp === 0 && (mant & 1n) === 1n)) mant += 1n;
            var exp = e - 54 + excess;
            if (mant >= (1n << 53n)) { mant >>= 1n; exp += 1; }
            return sign * Number(mant) * Math.pow(2, exp);
        }
        /* Zoned relativeTo: target = relativeTo + duration, then the
           difference back from relativeTo is DST-aware by construction. */
        function zonedTotal(durObj, rel, unitRaw) {
            var unit = singularUnit(unitRaw);
            if (unit === undefined) throw new TypeError('unit is required');
            if (UNIT_RANK[unit] === undefined)
                throw new RangeError('invalid unit: ' + unitRaw);
            var target = rel.zoned.add(durObj);
            var diffNs = target.epochNanoseconds - rel.zoned.epochNanoseconds;
            if (UNIT_RANK[unit] >= UNIT_RANK.hour) {
                var per = { hour: 3600000000000n, minute: 60000000000n,
                    second: 1000000000n, millisecond: 1000000n,
                    microsecond: 1000n, nanosecond: 1n }[unit];
                return rationalToNumber(diffNs, per);
            }
            if (diffNs === 0n) return 0;
            var sign = diffNs > 0n ? 1 : -1;
            var diff = rel.zoned.until(target, { largestUnit: unit });
            var r1 = diff[unit + 's'];
            var startDur = {}, endDur = {};
            startDur[unit + 's'] = r1;
            endDur[unit + 's'] = r1 + sign;
            var start = rel.zoned.add(startDur);
            var end = rel.zoned.add(endDur);
            var num = target.epochNanoseconds - start.epochNanoseconds;
            var den = end.epochNanoseconds - start.epochNanoseconds;
            if (den < 0n) { den = -den; num = -num; }
            return r1 + sign * rationalToNumber(num, den);
        }
        function zonedRound(durObj, rel, values) {
            var smallest = singularUnit(values.smallestUnit);
            var largest = singularUnit(values.largestUnit);
            if (smallest === undefined && largest === undefined)
                throw new RangeError(
                    'at least one of smallestUnit or largestUnit is required');
            if (smallest === undefined) smallest = 'nanosecond';
            if (largest === undefined || largest === 'auto') {
                var dur = parseDuration(durObj);
                var existing = dur.years ? 'year' : dur.months ? 'month'
                    : dur.weeks ? 'week' : dur.days ? 'day' : 'hour';
                largest = UNIT_RANK[existing] <= UNIT_RANK[smallest]
                    ? existing : smallest;
            }
            var target = rel.zoned.add(durObj);
            return rel.zoned.until(target, {
                largestUnit: largest, smallestUnit: smallest,
                roundingIncrement: values.roundingIncrement,
                roundingMode: values.roundingMode || 'halfExpand'
            });
        }
        defineMethod(proto, 'total', function (options) {
            if (!(this instanceof NDUR))
                throw new TypeError('Duration.prototype.total called on incompatible receiver');
            if (typeof options === 'string') {
                var unitShorthand = options;
                options = Object.create(null);
                options.unit = unitShorthand;
            }
            var read = readDurationOptions(options, ['relativeTo', 'unit']);
            var rel = read && read.rel;
            if (rel && rel.zoned && rel.cal !== 'iso8601')
                return zonedTotal(this, rel, read.values.unit);
            if (!rel || rel.cal === 'iso8601')
                return nativeMethod('Duration', 'total').call(this, read ? read.values : options);
            var unit = read.values.unit;
            if (unit === undefined) throw new TypeError('unit is required');
            if (unit.charAt(unit.length - 1) === 's') unit = unit.slice(0, -1);
            var dur = parseDuration(this);
            var startDays = rel.days, startTime = rel.time;
            var endDays = calAdd(rel.cal, startDays, dur, 'constrain');
            /* time part shifts end instant */
            var timeSec = (dur.hours || 0) * 3600 + (dur.minutes || 0) * 60 + (dur.seconds || 0) +
                ((dur.milliseconds || 0) * 1e6 + (dur.microseconds || 0) * 1e3 + (dur.nanoseconds || 0)) / 1e9;
            var totalDaysFloat = (endDays - startDays) + timeSec / 86400;
            if (unit === 'day') return totalDaysFloat;
            if (unit === 'week') return totalDaysFloat / 7;
            if (unit === 'hour') return totalDaysFloat * 24;
            if (unit === 'minute') return totalDaysFloat * 1440;
            if (unit === 'second') return totalDaysFloat * 86400;
            if (unit === 'millisecond') return totalDaysFloat * 86400000;
            if (unit === 'microsecond') return totalDaysFloat * 86400000000;
            if (unit === 'nanosecond') return totalDaysFloat * 86400000000000;
            if (unit === 'year' || unit === 'month') {
                var whole = calUntil(rel.cal, startDays, endDays, unit);
                var wholeCount = unit === 'year' ? whole.years : whole.months;
                var intermediate = calAdd(rel.cal, startDays,
                    unit === 'year' ? { years: wholeCount } : { months: wholeCount }, 'constrain');
                var next = calAdd(rel.cal, startDays,
                    unit === 'year' ? { years: wholeCount + Math.sign(totalDaysFloat || 1) }
                                    : { months: wholeCount + Math.sign(totalDaysFloat || 1) }, 'constrain');
                var denom = Math.abs(next - intermediate);
                var numer = (endDays + timeSec / 86400) - intermediate;
                return wholeCount + (denom ? numer / denom : 0);
            }
            throw new RangeError('invalid unit: ' + unit);
        }, 1);
        defineMethod(proto, 'round', function (options) {
            var read = readDurationOptions(options,
                ['largestUnit','relativeTo','roundingIncrement','roundingMode','smallestUnit']);
            var rel = read && read.rel;
            if (rel && rel.zoned && rel.cal !== 'iso8601')
                return zonedRound(this, rel, read.values);
            if (!rel || rel.cal === 'iso8601')
                return nativeMethod('Duration', 'round').call(this, read ? read.values : options);
            var largest = getLargestUnit(read.values, 'day',
                ['year','month','week','day','hour','minute','second',
                 'millisecond','microsecond','nanosecond'], true);
            if (['year','month','week','day'].indexOf(largest) < 0)
                return nativeMethod('Duration', 'round').call(this, read.values);
            var dur = parseDuration(this);
            var endDays = calAdd(rel.cal, rel.days, dur, 'constrain');
            var timeSec = (dur.hours || 0) * 3600 + (dur.minutes || 0) * 60 + (dur.seconds || 0);
            var endFloat = endDays + timeSec / 86400;
            var wholeDays = Math.round(endFloat - rel.days);
            var result = calUntil(rel.cal, rel.days, rel.days + wholeDays, largest);
            return durToTemporal(result);
        }, 1);
    })();

    /* Constructors + from/compare */
    var CTOR_LENGTHS = { PlainDate: 3, PlainDateTime: 3, PlainYearMonth: 2,
                         PlainMonthDay: 2, ZonedDateTime: 2 };
    function replaceConstructor(name, nativeCtor, ctorFn, statics) {
        var innerCtor = ctorFn;
        var wrapper = function () {
            if (!new.target)
                throw new TypeError("Constructor Temporal." + name + " requires 'new'");
            var obj = Reflect.construct(innerCtor, Array.prototype.slice.call(arguments), innerCtor);
            if (new.target !== wrapper)
                Object.setPrototypeOf(obj, new.target.prototype);
            return obj;
        };
        Object.defineProperty(wrapper, 'name', { value: name, configurable: true });
        Object.defineProperty(wrapper, 'length', { value: CTOR_LENGTHS[name] || 0, configurable: true });
        Object.defineProperty(wrapper, 'prototype', {
            value: nativeCtor.prototype, writable: false, enumerable: false, configurable: false
        });
        Object.defineProperty(nativeCtor.prototype, 'constructor', {
            value: wrapper, writable: true, enumerable: false, configurable: true
        });
        ctorFn = wrapper;
        Object.keys(statics).forEach(function (k) {
            var fn = statics[k];
            var holder = { m() { return fn.apply(this, arguments); } };
            var wrapped = holder.m;
            Object.defineProperty(wrapped, 'name', { value: k, configurable: true });
            Object.defineProperty(wrapped, 'length',
                { value: k === 'compare' ? 2 : 1, configurable: true });
            Object.defineProperty(ctorFn, k, {
                value: wrapped, writable: true, enumerable: false, configurable: true
            });
        });
        Object.defineProperty(T, name, {
            value: ctorFn, writable: true, enumerable: false, configurable: true
        });
        return ctorFn;
    }
    function intArg(v, what) {
        if (typeof v === 'bigint' || typeof v === 'symbol')
            throw new TypeError(what + ' must be a number');
        var n = Number(v);
        if (!Number.isFinite(n)) throw new RangeError(what + ' must be finite');
        return Math.trunc(n);
    }
    function calOfSafe(v) {
        return isTemporalDate(v) ? calOf(v) : 'iso8601';
    }
    function compareArgString(v, kind) {
        if (!isTemporalDate(v)) return bagWithTz(v);
        var parsed = parseDateLike(v, 'constrain');
        if (kind === 'PlainDateTime')
            return isoDateString(parsed.days) + 'T' + isoTimeString(parsed.time);
        if (kind === 'PlainYearMonth') {
            var iso = daysToIso(parsed.days);
            return { year: iso.year, month: iso.month,
                     referenceISODay: iso.day, calendar: 'iso8601' };
        }
        return isoDateString(parsed.days);
    }
    function compareImpl(a, b) {
        var pa = parseDateLike(a, 'constrain'), pb = parseDateLike(b, 'constrain');
        if (pa.days !== pb.days) return pa.days < pb.days ? -1 : 1;
        var ta = pa.time, tb = pb.time;
        var ka = [ta.hour, ta.minute, ta.second, ta.millisecond, ta.microsecond, ta.nanosecond];
        var kb = [tb.hour, tb.minute, tb.second, tb.millisecond, tb.microsecond, tb.nanosecond];
        for (var i = 0; i < ka.length; i++) if (ka[i] !== kb[i]) return ka[i] < kb[i] ? -1 : 1;
        return 0;
    }
    /* Read an iso8601 bag once, in alphabetical field order, and hand
       native a plain bag: native would otherwise read calendar/fields
       a second time and read options before the fields. */
    function sanitizeIsoBag(value, withTime) {
        if (value === null || typeof value !== 'object' || isTemporalDate(value))
            return null;
        var calProp = value.calendar;
        if (calProp !== undefined &&
            !(typeof calProp === 'string' && calProp.toLowerCase() === 'iso8601'))
            return null;
        var bag = {};
        if (calProp !== undefined) bag.calendar = calProp;
        var names = withTime
            ? ['day','hour','microsecond','millisecond','minute','month',
               'monthCode','nanosecond','second','year']
            : ['day','month','monthCode','year'];
        names.forEach(function (n) {
            var v = readField(value, n);
            if (n === 'monthCode' && v !== undefined &&
                !/^M\d\dL?$/.test(v))
                throw new RangeError('invalid monthCode');
            if (v !== undefined) bag[n] = v;
        });
        return bag;
    }
    var PlainDateCtor = replaceConstructor('PlainDate', NPD,
        function PlainDate(year, month, day, calendar) {
            if (!new.target) throw new TypeError("Constructor Temporal.PlainDate requires 'new'");
            var y = intArg(year, 'year'), m = intArg(month, 'month'), d = intArg(day, 'day');
            var cal = calendar === undefined ? 'iso8601' : calendarFromValue(calendar, true);
            if (cal === 'iso8601') return new NPD(y, m, d);
            /* constructor fields are ISO year/month/day */
            var isoCheck = new NPD(y, m, d);
            return makePlainDate(isoToDays(y, m, d), cal);
        }, {
            from: function from(value, options) {
                if (typeof value === 'string') {
                    if (isIsoLikeValue(value))
                        return delegateFrom(nativeStatics.PlainDate.from, value, options);
                    checkOptionsAfter(options, function () { parseDateLike(value, 'constrain', true, false); });
                    var parsedS = parseDateLike(value, getOverflow(options), true, false);
                    return makePlainDate(parsedS.days, parsedS.cal);
                }
                if (value === null || typeof value !== 'object')
                    throw new TypeError('invalid Temporal value');
                if (isTemporalDate(value)) {
                    var optsI = readFromOptions(options, [['overflow','string']]);
                    if (calOf(value) === 'iso8601')
                        return nativeStatics.PlainDate.from(
                            isoOtherArg(value, DATE_NAMES), optsI);
                    options = optsI;
                } else {
                    var bag = sanitizeBagNames(value, DATE_NAMES);
                    var opts = readFromOptions(options, [['overflow','string']]);
                    if (bag) return nativeStatics.PlainDate.from(bag, opts);
                    options = opts;
                }
                var opts = options;
                var overflow = opts && opts.overflow !== undefined
                    ? getOverflow(opts) : 'constrain';
                var parsed = parseDateLike(value, overflow, true, false);
                return makePlainDate(parsed.days, parsed.cal);
            },
            compare: function compare(a, b) {
                if (calOfSafe(a) === 'iso8601' && calOfSafe(b) === 'iso8601' &&
                    isIsoLikeValue(a) && isIsoLikeValue(b))
                    return nativeStatics.PlainDate.compare(
                        compareArgString(a, 'PlainDate'),
                        compareArgString(b, 'PlainDate'));
                return compareImpl(a, b);
            }
        });
    var PlainDateTimeCtor = replaceConstructor('PlainDateTime', NPDT,
        function PlainDateTime(year, month, day, hour, minute, second, millisecond,
                               microsecond, nanosecond, calendar) {
            if (!new.target) throw new TypeError("Constructor Temporal.PlainDateTime requires 'new'");
            var y = intArg(year, 'year'), m = intArg(month, 'month'), d = intArg(day, 'day');
            var time = {
                hour: hour === undefined ? 0 : intArg(hour, 'hour'),
                minute: minute === undefined ? 0 : intArg(minute, 'minute'),
                second: second === undefined ? 0 : intArg(second, 'second'),
                millisecond: millisecond === undefined ? 0 : intArg(millisecond, 'millisecond'),
                microsecond: microsecond === undefined ? 0 : intArg(microsecond, 'microsecond'),
                nanosecond: nanosecond === undefined ? 0 : intArg(nanosecond, 'nanosecond')
            };
            var cal = calendar === undefined ? 'iso8601' : calendarFromValue(calendar, true);
            if (cal === 'iso8601')
                return new NPDT(y, m, d, time.hour, time.minute, time.second,
                    time.millisecond, time.microsecond, time.nanosecond);
            var days = isoToDays(y, m, d);
            var isoCheck2 = new NPD(y, m, d);
            /* validate time ranges via native */
            var check = makePlainDateTime(days, time, 'iso8601');
            var tf = timeFieldsOf(check);
            if (tf.hour !== time.hour || tf.minute !== time.minute || tf.second !== time.second)
                throw new RangeError('time value out of range');
            return makePlainDateTime(days, time, cal);
        }, {
            from: function from(value, options) {
                if (typeof value === 'string') {
                    if (isIsoLikeValue(value))
                        return delegateFrom(nativeStatics.PlainDateTime.from, value, options);
                    checkOptionsAfter(options, function () { parseDateLike(value, 'constrain', true, true); });
                    var parsedS = parseDateLike(value, getOverflow(options), true, true);
                    return makePlainDateTime(parsedS.days, parsedS.time, parsedS.cal);
                }
                if (value === null || typeof value !== 'object')
                    throw new TypeError('invalid Temporal value');
                if (isTemporalDate(value)) {
                    var optsI = readFromOptions(options, [['overflow','string']]);
                    if (calOf(value) === 'iso8601') {
                        if (value instanceof NPD &&
                            isoDaysOf(value) <= isoToDays(-271821, 4, 19))
                            throw new RangeError(
                                'PlainDate is outside the PlainDateTime range');
                        return checkPdtRange(nativeStatics.PlainDateTime.from(
                            isoOtherArg(value, DATETIME_NAMES), optsI));
                    }
                    options = optsI;
                } else {
                    var bag = sanitizeBagNames(value, DATETIME_NAMES);
                    var opts = readFromOptions(options, [['overflow','string']]);
                    if (bag) return checkPdtRange(nativeStatics.PlainDateTime.from(bag, opts));
                    options = opts;
                }
                var opts = options;
                var overflow = opts && opts.overflow !== undefined
                    ? getOverflow(opts) : 'constrain';
                var parsed = parseDateLike(value, overflow, true, true);
                return makePlainDateTime(parsed.days, parsed.time, parsed.cal);
            },
            compare: function compare(a, b) {
                if (calOfSafe(a) === 'iso8601' && calOfSafe(b) === 'iso8601' &&
                    isIsoLikeValue(a) && isIsoLikeValue(b))
                    return nativeStatics.PlainDateTime.compare(
                        compareArgString(a, 'PlainDateTime'),
                        compareArgString(b, 'PlainDateTime'));
                return compareImpl(a, b);
            }
        });
    var PlainYearMonthCtor = replaceConstructor('PlainYearMonth', NPYM,
        function PlainYearMonth(year, month, calendar, referenceISODay) {
            if (!new.target) throw new TypeError("Constructor Temporal.PlainYearMonth requires 'new'");
            var y = intArg(year, 'year'), m = intArg(month, 'month');
            var cal = calendar === undefined ? 'iso8601' : calendarFromValue(calendar, true);
            var refDay = referenceISODay === undefined ? 1 : intArg(referenceISODay, 'referenceISODay');
            if (cal === 'iso8601') {
                var ymObj = referenceISODay === undefined
                    ? new NPYM(y, m) : new NPYM(y, m, 'iso8601', refDay);
                return tag(ymObj, 'iso8601', isoToDays(y, m, Math.min(refDay, isoMonthLen(y, m))));
            }
            var isoCheck3 = new NPYM(y, m, 'iso8601', refDay);
            return makeYearMonth(isoToDays(y, m, Math.min(refDay, isoMonthLen(y, m))), cal);
        }, {
            from: function from(value, options) {
                if (typeof value !== 'string' && !isTemporalDate(value)) {
                    if (value === null || typeof value !== 'object')
                        throw new TypeError('invalid Temporal value');
                    var bagYM = sanitizeBagNames(value, ['month','monthCode','year']);
                    var optsYM = readFromOptions(options, [['overflow','string']]);
                    if (bagYM) {
                        var nativeYM2 = nativeStatics.PlainYearMonth.from(bagYM, optsYM);
                        return tag(nativeYM2, 'iso8601', undefined);
                    }
                    options = optsYM;
                }
                if (isIsoLikeValue(value)) {
                    var nativeYM = delegateFrom(nativeStatics.PlainYearMonth.from, value, options);
                    /* referenceISODay is 1 for iso8601 from() except when
                       copying an instance with an explicit reference day */
                    var refDays = (value instanceof NPYM) ? isoDaysOf(value) : undefined;
                    return tag(nativeYM, 'iso8601', refDays);
                }
                var overflow = getOverflow(options);
                if (value instanceof NPYM) {
                    var f0 = calFields(calOf(value), isoDaysOf(value));
                    var d0 = calDaysFromFields(calOf(value),
                        { year: f0.year, month: f0.month, day: 1 }, 'constrain');
                    return makeYearMonth(d0, calOf(value));
                }
                if (value !== null && typeof value === 'object') {
                    /* PlainYearMonth fields: day is not read at all */
                    var calYM = calendarFromValue(value.calendar) || 'iso8601';
                    var fieldsYM = {
                        era: readField(value, 'era'),
                        eraYear: readField(value, 'eraYear'),
                        month: readField(value, 'month'),
                        monthCode: readField(value, 'monthCode'),
                        year: readField(value, 'year'), day: 1
                    };
                    return makeYearMonth(
                        calDaysFromFields(calYM, fieldsYM, overflow), calYM);
                }
                var parsed = parseDateLike(value, overflow);
                var f = calFields(parsed.cal, parsed.days);
                var days = calDaysFromFields(parsed.cal,
                    { year: f.year, month: f.month, day: 1 }, 'constrain');
                return makeYearMonth(days, parsed.cal);
            },
            compare: function compare(a, b) {
                if (calOfSafe(a) === 'iso8601' && calOfSafe(b) === 'iso8601' &&
                    isIsoLikeValue(a) && isIsoLikeValue(b)) {
                    /* native validates; reference day (from an instance
                       or referenceISODay field, not a string's day
                       component) decides the order */
                    nativeStatics.PlainYearMonth.compare(
                        compareArgString(a, 'PlainYearMonth'),
                        compareArgString(b, 'PlainYearMonth'));
                    var key = function (v) {
                        if (typeof v === 'string') {
                            /* a string's day/time components do not
                               count, and may lie outside the PlainDate
                               range at the PlainYearMonth limits
                               (e.g. "-271821-04-01", "+275760-09-30"),
                               so key on the year/month alone; native
                               compare above already validated it */
                            var ym = nativeStatics.PlainYearMonth.from(v);
                            return isoToDays(ym.year, ym.month, 1);
                        }
                        var parsed = parseDateLike(v, 'constrain');
                        if (v instanceof NPYM) return parsed.days;
                        if (v !== null && typeof v === 'object' &&
                            v.referenceISODay !== undefined)
                            return parsed.days;
                        var iso = daysToIso(parsed.days);
                        return isoToDays(iso.year, iso.month, 1);
                    };
                    var ka = key(a), kb = key(b);
                    return ka < kb ? -1 : (ka > kb ? 1 : 0);
                }
                return compareImpl(a, b);
            }
        });
    var PlainMonthDayCtor = replaceConstructor('PlainMonthDay', NPMD,
        function PlainMonthDay(month, day, calendar, referenceISOYear) {
            if (!new.target) throw new TypeError("Constructor Temporal.PlainMonthDay requires 'new'");
            var m = intArg(month, 'month'), d = intArg(day, 'day');
            var cal = calendar === undefined ? 'iso8601' : calendarFromValue(calendar, true);
            var refYear = referenceISOYear === undefined ? 1972 : intArg(referenceISOYear, 'referenceISOYear');
            if (cal === 'iso8601') {
                var mdObj = referenceISOYear === undefined
                    ? new NPMD(m, d) : new NPMD(m, d, 'iso8601', refYear);
                return tag(mdObj, 'iso8601',
                    isoToDays(refYear, m, Math.min(d, isoMonthLen(refYear, m))));
            }
            var isoCheck4 = new NPMD(m, d, 'iso8601', refYear);
            return makeMonthDay(isoToDays(refYear, m, Math.min(d, isoMonthLen(refYear, m))), cal);
        }, {
            from: function from(value, options) {
                if (typeof value === 'string') validateMonthDayString(value);
                if (typeof value !== 'string' && !isTemporalDate(value)) {
                    if (value === null || typeof value !== 'object')
                        throw new TypeError('invalid Temporal value');
                    var bagMD = sanitizeBagNames(value, DATE_NAMES);
                    var optsMD = readFromOptions(options, [['overflow','string']]);
                    if (bagMD) {
                        if (bagMD.day !== undefined && bagMD.day < 1)
                            throw new RangeError('day value out of range');
                        var nativeMD2 = nativeStatics.PlainMonthDay.from(bagMD, optsMD);
                        return tag(nativeMD2, 'iso8601', undefined);
                    }
                    options = optsMD;
                }
                if (isIsoLikeValue(value)) {
                    var nativeMD = delegateFrom(nativeStatics.PlainMonthDay.from, value, options);
                    /* referenceISOYear is 1972 for iso8601 from() except
                       when copying an instance with explicit reference */
                    var refDays = (value instanceof NPMD) ? isoDaysOf(value) : undefined;
                    return tag(nativeMD, 'iso8601', refDays);
                }
                var overflow = getOverflow(options);
                if (value instanceof NPMD) {
                    var f0 = calFields(calOf(value), isoDaysOf(value));
                    return makeMonthDay(monthDayReferenceDays(calOf(value), f0.monthCode, f0.day, overflow), calOf(value));
                }
                if (value !== null && typeof value === 'object' && !isTemporalDate(value)) {
                    var cal = calendarFromValue(value.calendar) || 'iso8601';
                    var monthCode = readField(value, 'monthCode');
                    var day = readField(value, 'day');
                    if (day === undefined) throw new TypeError('day is required');
                    var hasEras = CAL[cal] && CAL[cal].eras &&
                        CAL[cal].eras.length > 0;
                    if (value.year !== undefined || value.month !== undefined ||
                        (hasEras && (value.era !== undefined ||
                                     value.eraYear !== undefined))) {
                        /* validate conflicts and range via full field resolution */
                        var full = parseDateLike(value, overflow);
                        var isoY = daysToIso(full.days).year;
                        if (isoY < -271821 || isoY > 275760)
                            throw new RangeError('PlainMonthDay year out of range');
                        if (monthCode !== undefined && value.month !== undefined) {
                            var ff = calFields(cal, full.days);
                            if (ff.monthCode !== monthCode || ff.month !== readField(value, 'month'))
                                throw new RangeError('month and monthCode conflict');
                        }
                        var f2 = calFields(cal, full.days);
                        return makeMonthDay(
                            monthDayReferenceDays(cal, f2.monthCode, f2.day, overflow), cal);
                    }
                    if (monthCode !== undefined && value.month === undefined &&
                        value.year === undefined &&
                        (!hasEras || value.era === undefined)) {
                        if (cal === 'iso8601') {
                            var pc = parseMonthCode(monthCode);
                            return new NPMD(pc.num, day);
                        }
                        return makeMonthDay(monthDayReferenceDays(cal, monthCode, day, overflow), cal);
                    }
                }
                var parsed = parseDateLike(value, overflow);
                var f = calFields(parsed.cal, parsed.days);
                return makeMonthDay(monthDayReferenceDays(parsed.cal, f.monthCode, f.day, overflow), parsed.cal);
            }
        });
    var ZonedDateTimeCtor = replaceConstructor('ZonedDateTime', NZDT,
        function ZonedDateTime(epochNanoseconds, timeZone, calendar) {
            if (!new.target) throw new TypeError("Constructor Temporal.ZonedDateTime requires 'new'");
            var cal = calendar === undefined ? 'iso8601' : calendarFromValue(calendar, true);
            var result = new NZDT(epochNanoseconds, timeZone);
            return tag(result, cal);
        }, {
            from: function from(value, options) {
                if (typeof value !== 'string' && !isTemporalDate(value)) {
                    if (value === null || typeof value !== 'object')
                        throw new TypeError('invalid Temporal value');
                    var bagZ = sanitizeBagNames(value, ZONED_NAMES);
                    var optsZ = readFromOptions(options,
                        [['disambiguation','string'],['offset','string'],['overflow','string']]);
                    if (bagZ) return nativeStatics.ZonedDateTime.from(bagZ, optsZ);
                    options = optsZ;
                }
                if (isIsoLikeValue(value)) {
                    return delegateFrom(nativeStatics.ZonedDateTime.from, bagWithTz(value), options, true);
                }
                if (value instanceof NZDT) {
                    var copy = nativeMethod('ZonedDateTime', 'withCalendar').call(value, 'iso8601');
                    return tag(copy, calOf(value));
                }
                if (typeof value === 'string') {
                    var ex = extractCalendarAnnotation(value);
                    var cal = ex.calendar ? canonicalizeCalendar(ex.calendar, true) : 'iso8601';
                    var rz = NZDT.from(ex.stripped, options);
                    return tag(rz, cal);
                }
                if (value !== null && typeof value === 'object') {
                    var cal2 = calendarFromValue(value.calendar) || 'iso8601';
                    var tz = tzFromValue(value.timeZone);
                    if (tz === undefined) throw new TypeError('timeZone is required');
                    var parsed = parseDateLike(value, getOverflow(options), true);
                    validateZdtOptions(options);
                    if (options === undefined)
                        return zonedFromBag(value, parsed);
                    var time = parsed.time;
                    var str = isoDateString(parsed.days) + 'T' +
                        isoTimeString(time);
                    if (value.offset !== undefined) str += value.offset;
                    str += '[' + tz + ']';
                    var result = NZDT.from(str, options);
                    if (value.offset !== undefined &&
                        (options.offset === undefined ||
                         options.offset === 'reject')) {
                        var want = (value.offset === 'Z' || value.offset === 'z')
                            ? 0 : parseOffsetSeconds(value.offset);
                        if (want === null ||
                            parseOffsetSeconds(result.offset) !== want)
                            throw new RangeError('offset does not match time zone');
                    }
                    return tag(result, cal2);
                }
                throw new TypeError('invalid ZonedDateTime value');
            },
            compare: function compare(a, b) {
                var stripCal = function (v) {
                    var ex = extractCalendarAnnotation(v);
                    if (ex.calendar) canonicalizeCalendar(ex.calendar, true);
                    return ex.stripped;
                };
                var za2 = typeof a === 'string' ? stripCal(a)
                    : isTemporalDate(a) ? a : sanitizeBagNames(a, ZONED_NAMES);
                var zb2 = typeof b === 'string' ? stripCal(b)
                    : isTemporalDate(b) ? b : sanitizeBagNames(b, ZONED_NAMES);
                if (za2 && zb2 &&
                    !(a instanceof NZDT && calOf(a) !== 'iso8601') &&
                    !(b instanceof NZDT && calOf(b) !== 'iso8601'))
                    return nativeStatics.ZonedDateTime.compare(za2, zb2);
                var za = a instanceof NZDT ? a : ZonedDateTimeCtor.from(a);
                var zb = b instanceof NZDT ? b : ZonedDateTimeCtor.from(b);
                var ea = za.epochNanoseconds, eb = zb.epochNanoseconds;
                return ea < eb ? -1 : (ea > eb ? 1 : 0);
            }
        });
    /* Duration.compare with non-iso relativeTo */
    (function () {
        var nativeCompare = NDUR.compare;
        var compareHolder = { compare(one, two, options) {
                var d1obj = NDUR.from(one), d2obj = NDUR.from(two);
                if (options !== undefined &&
                    !isObjLike(options))
                    throw new TypeError('options must be an object');
                var relValue = options ? options.relativeTo : undefined;
                if (relValue === undefined)
                    return nativeCompare(d1obj, d2obj, {});
                var rel = null, nativeRel = relValue, relBagTz = undefined;
                if (typeof relValue === 'string') {
                    rel = parseDateLike(relValue, 'constrain');
                } else if (isTemporalDate(relValue)) {
                    rel = parseDateLike(relValue, 'constrain');
                    var iso = daysToIso(rel.days);
                    nativeRel = { year: iso.year, month: iso.month, day: iso.day,
                        hour: rel.time.hour, minute: rel.time.minute,
                        second: rel.time.second, millisecond: rel.time.millisecond,
                        microsecond: rel.time.microsecond,
                        nanosecond: rel.time.nanosecond, calendar: 'iso8601' };
                    if (rel.kind === 'ZonedDateTime')
                        nativeRel.timeZone = relValue.timeZoneId;
                } else if (relValue !== null && typeof relValue === 'object') {
                    var relBag = {};
                    var calVal = relValue.calendar;
                    var calId = calVal === undefined ? 'iso8601'
                        : calendarFromValue(calVal);
                    var names = ['calendar','day','era','eraYear','hour','microsecond',
                     'millisecond','minute','month','monthCode','nanosecond',
                     'offset','second','timeZone','year'];
                    if (!ERA_NAMES[calId])
                        names = names.filter(function (n) {
                            return n !== 'era' && n !== 'eraYear';
                        });
                    names.forEach(function (n) {
                        var v = n === 'calendar' ? calVal
                            : n === 'timeZone' ? relValue[n] : readField(relValue, n);
                        if (v !== undefined) relBag[n] = v;
                    });
                    rel = parseDateLike(relBag, 'constrain');
                    relBagTz = relBag.timeZone;
                    nativeRel = bagWithTz(relBag);
                } else {
                    throw new TypeError('relativeTo must be a string or object');
                }
                var relZoned = null;
                if (relValue instanceof NZDT) relZoned = relValue;
                else if (typeof relValue === 'string' &&
                         (relValue.match(/\[([^\]]+)\]/g) || []).some(
                             function (a) { return !/^\[!?u-ca=/i.test(a); }))
                    relZoned = T.ZonedDateTime.from(relValue);
                else if (relBagTz !== undefined)
                    relZoned = T.ZonedDateTime.from(nativeRel);
                var hasDateUnit = function (dur) {
                    return dur.years || dur.months || dur.weeks || dur.days;
                };
                if (relZoned && (hasDateUnit(d1obj) || hasDateUnit(d2obj))) {
                    /* Zoned relativeTo with a date-unit duration:
                       compare by the exact instants reached, so DST
                       day lengths count. A RangeError from adding
                       (result outside the valid range) propagates,
                       as AddZonedDateTime requires. Time-only
                       durations fall through to native comparison
                       and never add to the relativeTo. */
                    var e1 = relZoned.add(d1obj).epochNanoseconds;
                    var e2 = relZoned.add(d2obj).epochNanoseconds;
                    return e1 < e2 ? -1 : (e1 > e2 ? 1 : 0);
                }
                if (!rel || rel.cal === 'iso8601')
                    return nativeCompare(d1obj, d2obj, { relativeTo: nativeRel });
                var d1 = parseDuration(d1obj), d2 = parseDuration(d2obj);
                var e1 = calAdd(rel.cal, rel.days, d1, 'constrain');
                var e2 = calAdd(rel.cal, rel.days, d2, 'constrain');
                if (e1 !== e2) return e1 < e2 ? -1 : 1;
                var t1 = (d1.hours || 0) * 3600 + (d1.minutes || 0) * 60 + (d1.seconds || 0);
                var t2 = (d2.hours || 0) * 3600 + (d2.minutes || 0) * 60 + (d2.seconds || 0);
                return t1 < t2 ? -1 : (t1 > t2 ? 1 : 0);
        } };
        Object.defineProperty(compareHolder.compare, 'length', { value: 2, configurable: true });
        Object.defineProperty(NDUR, 'compare', {
            value: compareHolder.compare,
            writable: true, enumerable: false, configurable: true
        });
    })();
    /* Temporal.Now calendar variants */
    (function () {
        var Now = T.Now;
        var def = function (name, fn, len) {
            Object.defineProperty(fn, 'name', { value: name, configurable: true });
            Object.defineProperty(fn, 'length', { value: len, configurable: true });
            Object.defineProperty(Now, name, {
                value: fn, writable: true, enumerable: false, configurable: true
            });
        };
        ['plainDateISO', 'plainDateTimeISO', 'plainTimeISO', 'zonedDateTimeISO']
            .forEach(function (name) {
                var nativeNow = Now[name];
                var holder = { m(tz) {
                    return tz === undefined ? nativeNow() : nativeNow(tzFromValue(tz));
                } };
                def(name, holder.m, 0);
            });
    })();

    /* ================= Intl overlay ================= */
    var GREG_MONTHS = ['January','February','March','April','May','June','July',
        'August','September','October','November','December'];
    var MONTH_NAMES = {
        gregory: GREG_MONTHS, buddhist: GREG_MONTHS, roc: GREG_MONTHS, japanese: GREG_MONTHS,
        iso8601: GREG_MONTHS,
        coptic: ['Tout','Baba','Hator','Kiahk','Toba','Amshir','Baramhat','Baramouda',
                 'Bashans','Paona','Epep','Mesra','Nasie'],
        ethiopic: ['Meskerem','Tekemt','Hedar','Tahsas','Ter','Yekatit','Megabit','Miazia',
                   'Genbot','Sene','Hamle','Nehasse','Pagumen'],
        ethioaa: ['Meskerem','Tekemt','Hedar','Tahsas','Ter','Yekatit','Megabit','Miazia',
                  'Genbot','Sene','Hamle','Nehasse','Pagumen'],
        hebrew: { M01:'Tishri', M02:'Heshvan', M03:'Kislev', M04:'Tevet', M05:'Shevat',
                  M05L:'Adar I', M06:'Adar', M07:'Nisan', M08:'Iyar', M09:'Sivan',
                  M10:'Tamuz', M11:'Av', M12:'Elul' },
        indian: ['Chaitra','Vaisakha','Jyaistha','Asadha','Shravana','Bhadra','Ashvina',
                 'Kartika','Agrahayana','Pausa','Magha','Phalguna'],
        persian: ['Farvardin','Ordibehesht','Khordad','Tir','Mordad','Shahrivar','Mehr',
                  'Aban','Azar','Dey','Bahman','Esfand'],
        'islamic-civil': null, 'islamic-tbla': null, 'islamic-umalqura': null
    };
    var ISLAMIC_MONTHS = ['Muharram','Safar','Rabiʻ I','Rabiʻ II','Jumada I','Jumada II',
        'Rajab','Shaʻban','Ramadan','Shawwal','Dhuʻl-Qiʻdah','Dhuʻl-Hijjah'];
    MONTH_NAMES['islamic-civil'] = ISLAMIC_MONTHS;
    MONTH_NAMES['islamic-tbla'] = ISLAMIC_MONTHS;
    MONTH_NAMES['islamic-umalqura'] = ISLAMIC_MONTHS;
    var CHINESE_MONTHS = ['First Month','Second Month','Third Month','Fourth Month',
        'Fifth Month','Sixth Month','Seventh Month','Eighth Month','Ninth Month',
        'Tenth Month','Eleventh Month','Twelfth Month'];
    MONTH_NAMES.chinese = CHINESE_MONTHS;
    MONTH_NAMES.dangi = CHINESE_MONTHS;
    var ERA_NAMES = {
        gregory: { ce: ['AD','Anno Domini','A'], bce: ['BC','Before Christ','B'] },
        buddhist: { be: ['BE','BE','BE'] },
        roc: { roc: ['Minguo','Minguo','Minguo'], broc: ['Before R.O.C.','Before R.O.C.','Before R.O.C.'] },
        japanese: { meiji: ['Meiji','Meiji','M'], taisho: ['Taisho','Taisho','T'],
                    showa: ['Showa','Showa','S'], heisei: ['Heisei','Heisei','H'],
                    reiwa: ['Reiwa','Reiwa','R'], ce: ['AD','Anno Domini','A'],
                    bce: ['BC','Before Christ','B'] },
        coptic: { am: ['AM','Anno Martyrum','AM'] },
        ethiopic: { am: ['AM','AM','AM'], aa: ['AA','AA','AA'] },
        ethioaa: { aa: ['AA','AA','AA'] },
        hebrew: { am: ['AM','AM','AM'] },
        indian: { shaka: ['Śaka','Śaka','Śaka'] },
        persian: { ap: ['AP','AP','AP'] },
        'islamic-civil': { ah: ['AH','Anno Hegirae','AH'], bh: ['BH','Before Hijra','BH'] },
        'islamic-tbla': { ah: ['AH','Anno Hegirae','AH'], bh: ['BH','Before Hijra','BH'] },
        'islamic-umalqura': { ah: ['AH','Anno Hegirae','AH'], bh: ['BH','Before Hijra','BH'] }
    };
    var CALENDAR_DISPLAY_NAMES = {
        buddhist: 'Buddhist Calendar', chinese: 'Chinese Calendar',
        coptic: 'Coptic Calendar', dangi: 'Dangi Calendar',
        ethioaa: 'Ethiopic Amete Alem Calendar', ethiopic: 'Ethiopic Calendar',
        gregory: 'Gregorian Calendar', hebrew: 'Hebrew Calendar',
        indian: 'Indian National Calendar', 'islamic-civil': 'Islamic Civil Calendar',
        'islamic-tbla': 'Islamic Tabular Calendar',
        'islamic-umalqura': 'Islamic Umm al-Qura Calendar',
        iso8601: 'ISO-8601 Calendar', japanese: 'Japanese Calendar',
        persian: 'Persian Calendar', roc: 'Minguo Calendar'
    };
    function monthName(cal, f, style) {
        var names = MONTH_NAMES[cal];
        var name;
        if (Array.isArray(names)) {
            var pc = parseMonthCode(f.monthCode);
            name = names[pc.num - 1];
            if (pc.leap && (cal === 'chinese' || cal === 'dangi'))
                name = 'Leap ' + name;
            if (cal === 'hebrew') name = names[f.monthCode];
        } else if (names) {
            name = names[f.monthCode];
            /* Adar in a leap year is Adar II */
            if (cal === 'hebrew' && f.monthCode === 'M06' && f.monthsInYear === 13)
                name = 'Adar II';
        }
        if (!name) name = String(f.month);
        if (style === 'short') return name.slice(0, 3);
        if (style === 'narrow') return name.charAt(0);
        return name;
    }
    function sexagenary(year) {
        var stems = ['jia','yi','bing','ding','wu','ji','geng','xin','ren','gui'];
        var branches = ['zi','chou','yin','mao','chen','si','wu','wei','shen','you','xu','hai'];
        var idx = mod(year - 4, 60);
        return stems[idx % 10] + '-' + branches[idx % 12];
    }

    function sexagenaryHanzi(year) {
        var stems = ['甲','乙','丙','丁','戊','己','庚','辛','壬','癸'];
        var branches = ['子','丑','寅','卯','辰','巳','午','未','申','酉','戌','亥'];
        var idx = mod(year - 4, 60);
        return stems[idx % 10] + branches[idx % 12];
    }
    var NativeDTF = Intl.DateTimeFormat;
    var FallbackSymbol = Symbol('IntlLegacyConstructedSymbol');
    var boundFormatCache = new WeakMap();
    var dtfStore = new WeakMap();
    var nativeDTFRef = null;
    function localeCalendarFromTag(tag) {
        if (typeof tag !== 'string') return undefined;
        var parts = tag.toLowerCase().split('-');
        var uIdx = parts.indexOf('u');
        if (uIdx < 0) return undefined;
        for (var i = uIdx + 1; i + 1 < parts.length; i++) {
            if (parts[i] === 'ca') {
                var known = ['islamic','civil','tbla','umalqura','rgsa','gregory',
                    'buddhist','chinese','coptic','dangi','ethioaa','ethiopic',
                    'amete','alem','hebrew','indian','iso8601','japanese',
                    'persian','roc','islamicc'];
                var keep = [];
                for (var j = i + 1; j < parts.length; j++) {
                    if (known.indexOf(parts[j]) >= 0) keep.push(parts[j]);
                    else break;
                }
                if (keep.length) return keep.join('-');
                return undefined;
            }
            if (parts[i].length === 2) i++; /* skip other key values roughly */
        }
        return undefined;
    }
    function defaultCalendarForLocale(locales) {
        var tag = null;
        if (typeof locales === 'string') tag = locales;
        else if (Array.isArray(locales) && locales.length) tag = String(locales[0]);
        else if (locales && typeof locales === 'object') tag = String(locales);
        if (!tag) return 'gregory';
        var lang = tag.split('-')[0].toLowerCase();
        if (lang === 'th') return 'buddhist';
        return 'gregory';
    }
    function DTFConstructor(locales, options) {
        var legacyThis = null;
        if (!new.target) {
            if (this && (typeof this === 'object' || typeof this === 'function') &&
                NativeDTF.prototype.isPrototypeOf(this)) {
                legacyThis = this;
            } else {
                return new DTFConstructor(locales, options);
            }
        }
        var instance;
        if (new.target && new.target !== DTFConstructor) {
            instance = Reflect.construct(NativeDTF, [locales, options], new.target);
        } else {
            instance = new NativeDTF(locales, options);
        }
        var ro = nativeDTFRef.resolvedOptions.call(instance);
        var calendar = ro.calendar || 'gregory';
        if (!ro.calendar) calendar = defaultCalendarForLocale(locales);
        var snap = Object.create(null);
        ['weekday','era','year','month','day','dayPeriod','hour','minute',
         'second','fractionalSecondDigits','timeZoneName','dateStyle',
         'timeStyle','hourCycle','hour12','timeZone','numberingSystem']
        .forEach(function (k) { if (ro[k] !== undefined) snap[k] = ro[k]; });
        var info = { calendar: calendar, locales: ro.locale || locales, options: snap };
        dtfStore.set(instance, info);
        if (legacyThis) {
            Object.defineProperty(legacyThis, FallbackSymbol, {
                value: instance, writable: false, enumerable: false, configurable: false
            });
            dtfStore.set(legacyThis, info);
            return legacyThis;
        }
        return instance;
    }
    Object.defineProperty(DTFConstructor, 'name', { value: 'DateTimeFormat', configurable: true });
    Object.defineProperty(DTFConstructor, 'length', { value: 0, configurable: true });
    Object.defineProperty(DTFConstructor, 'prototype', {
        value: NativeDTF.prototype, writable: false, enumerable: false, configurable: false
    });
    Object.defineProperty(NativeDTF.prototype, 'constructor', {
        value: DTFConstructor, writable: true, enumerable: false, configurable: true
    });
    if (NativeDTF.supportedLocalesOf) {
        Object.defineProperty(DTFConstructor, 'supportedLocalesOf', {
            value: NativeDTF.supportedLocalesOf, writable: true,
            enumerable: false, configurable: true
        });
    }
    Object.defineProperty(Intl, 'DateTimeFormat', {
        value: DTFConstructor, writable: true, enumerable: false, configurable: true
    });
    var nativeDTF = {
        format: Object.getOwnPropertyDescriptor(NativeDTF.prototype, 'format'),
        formatToParts: NativeDTF.prototype.formatToParts,
        formatRange: NativeDTF.prototype.formatRange,
        formatRangeToParts: NativeDTF.prototype.formatRangeToParts,
        resolvedOptions: NativeDTF.prototype.resolvedOptions
    };
    nativeDTFRef = nativeDTF;
    function unwrapDTF(obj) {
        if (obj && (typeof obj === 'object' || typeof obj === 'function') &&
            Object.prototype.hasOwnProperty.call(obj, FallbackSymbol))
            return obj[FallbackSymbol];
        return obj;
    }
    function dtfInfo(dtf) {
        dtf = unwrapDTF(dtf);
        var info = dtfStore.get(dtf);
        if (info) return info;
        /* instance created before patch / by native code */
        var ro = nativeDTF.resolvedOptions.call(dtf);
        var snap = Object.create(null);
        ['weekday','era','year','month','day','dayPeriod','hour','minute',
         'second','fractionalSecondDigits','timeZoneName','dateStyle',
         'timeStyle','hourCycle','hour12','timeZone','numberingSystem']
        .forEach(function (k) { if (ro[k] !== undefined) snap[k] = ro[k]; });
        return { calendar: ro.calendar || 'gregory', locales: ro.locale, options: snap };
    }
    defineMethod(NativeDTF.prototype, 'resolvedOptions', function () {
        var self = unwrapDTF(this);
        if (!dtfStore.has(self)) {
            try { nativeDTF.resolvedOptions.call(self); }
            catch (e) { throw new TypeError('incompatible receiver'); }
        }
        var ro = nativeDTF.resolvedOptions.call(self);
        var info = dtfInfo(self);
        ro.calendar = info.calendar;
        if (typeof ro.locale === 'string' && ro.locale.indexOf('-ca-') >= 0) {
            var lp = ro.locale.split('-');
            var caIdx = lp.indexOf('ca');
            if (caIdx > 0) {
                var knownSeg = ['islamic','civil','tbla','umalqura','rgsa','gregory',
                    'buddhist','chinese','coptic','dangi','ethioaa','ethiopic',
                    'amete','alem','hebrew','indian','iso8601','japanese',
                    'persian','roc','islamicc'];
                var endIdx = caIdx + 1;
                while (endIdx < lp.length && knownSeg.indexOf(lp[endIdx].toLowerCase()) >= 0)
                    endIdx++;
                lp.splice(caIdx + 1, endIdx - caIdx - 1, info.calendar);
                ro.locale = lp.join('-');
            }
        }
        return ro;
    }, 0);
    /* Build formatToParts for a wall-clock ISO date/time in calendar cal,
       using the native (gregory) formatter as the pattern template. */
    function calendarParts(dtf, info, days, time, kind) {
        var ro = nativeDTF.resolvedOptions.call(dtf);
        var opts = Object.create(null);
        Object.keys(info.options || {}).forEach(function (k) { opts[k] = info.options[k]; });
        delete opts.calendar;
        var cal = info.calendar;
        var f = calFields(cal, days);
        var iso = daysToIso(days);
        var ms = Date.UTC(iso.year, iso.month - 1, iso.day,
            time ? time.hour : 12, time ? time.minute : 0, time ? time.second : 0,
            time ? (time.millisecond || 0) : 0);
        if (!Number.isFinite(ms) || Math.abs(ms) > 8.64e15) {
            var wd = mod(days + 4, 7);
            ms = Date.UTC(2021, 7, 1 + wd, time ? time.hour : 12,
                time ? time.minute : 0, time ? time.second : 0,
                time ? (time.millisecond || 0) : 0);
        }
        /* template in UTC so wall fields match exactly */
        var templateOpts = Object.create(null);
        Object.keys(opts).forEach(function (k) { templateOpts[k] = opts[k]; });
        templateOpts.timeZone = 'UTC';
        if (kind === 'PlainYearMonth') {
            var ds1 = templateOpts.dateStyle;
            if (!templateOpts.month && !templateOpts.year && !ds1 &&
                (templateOpts.day || templateOpts.weekday || templateOpts.hour ||
                 templateOpts.minute || templateOpts.second || templateOpts.timeStyle))
                throw new TypeError('no overlap between options and PlainYearMonth');
            delete templateOpts.day; delete templateOpts.weekday;
            delete templateOpts.hour; delete templateOpts.minute;
            delete templateOpts.second; delete templateOpts.timeStyle;
            delete templateOpts.timeZoneName; delete templateOpts.dayPeriod;
            delete templateOpts.fractionalSecondDigits;
            if (ds1) {
                if (!templateOpts.year)
                    templateOpts.year = (ds1 === 'short') ? '2-digit' : 'numeric';
                if (!templateOpts.month)
                    templateOpts.month = (ds1 === 'full' || ds1 === 'long') ? 'long'
                        : ds1 === 'medium' ? 'short' : 'numeric';
            } else if (!templateOpts.month && !templateOpts.year) {
                templateOpts.year = 'numeric'; templateOpts.month = 'numeric';
            }
            delete templateOpts.dateStyle;
        }
        if (kind === 'PlainMonthDay') {
            var ds2 = templateOpts.dateStyle;
            if (!templateOpts.month && !templateOpts.day && !ds2 &&
                (templateOpts.year || templateOpts.weekday || templateOpts.hour ||
                 templateOpts.minute || templateOpts.second || templateOpts.timeStyle))
                throw new TypeError('no overlap between options and PlainMonthDay');
            delete templateOpts.year; delete templateOpts.era;
            delete templateOpts.weekday;
            delete templateOpts.hour; delete templateOpts.minute;
            delete templateOpts.second; delete templateOpts.timeStyle;
            delete templateOpts.timeZoneName; delete templateOpts.dayPeriod;
            delete templateOpts.fractionalSecondDigits;
            if (ds2) {
                if (!templateOpts.month)
                    templateOpts.month = (ds2 === 'full' || ds2 === 'long') ? 'long'
                        : ds2 === 'medium' ? 'short' : 'numeric';
                if (!templateOpts.day) templateOpts.day = 'numeric';
            } else if (!templateOpts.month && !templateOpts.day) {
                templateOpts.month = 'numeric'; templateOpts.day = 'numeric';
            }
            delete templateOpts.dateStyle;
        }
        if (kind === 'PlainDate') {
            delete templateOpts.hour; delete templateOpts.minute; delete templateOpts.second;
            delete templateOpts.timeStyle; delete templateOpts.timeZoneName;
            delete templateOpts.dayPeriod; delete templateOpts.fractionalSecondDigits;
        }
        if (templateOpts.era !== undefined && !templateOpts.dateStyle &&
            !templateOpts.timeStyle && !templateOpts.year && !templateOpts.month &&
            !templateOpts.day && !templateOpts.weekday && !templateOpts.hour &&
            !templateOpts.minute && !templateOpts.second && !templateOpts.dayPeriod &&
            !templateOpts.timeZoneName && templateOpts.fractionalSecondDigits === undefined) {
            if (kind === 'PlainYearMonth') { templateOpts.year = 'numeric'; templateOpts.month = 'numeric'; }
            else if (kind === 'PlainMonthDay') { templateOpts.month = 'numeric'; templateOpts.day = 'numeric'; delete templateOpts.era; }
            else if (kind === 'PlainTime') { templateOpts.hour = 'numeric'; templateOpts.minute = 'numeric'; templateOpts.second = 'numeric'; }
            else { templateOpts.year = 'numeric'; templateOpts.month = 'numeric'; templateOpts.day = 'numeric'; }
        }
        var template;
        var cacheKey = kind + '|' + JSON.stringify(templateOpts);
        if (!info._tcache) info._tcache = Object.create(null);
        template = info._tcache[cacheKey];
        if (!template) {
            try { template = new NativeDTF(info.locales, templateOpts); }
            catch (e) { template = new NativeDTF('en', templateOpts); }
            info._tcache[cacheKey] = template;
        }
        var parts = nativeDTF.formatToParts.call(template, ms);
        var tro = nativeDTF.resolvedOptions.call(template);
        var eraStyle = opts.era;
        var yearStyle = tro.year || opts.year ||
            (opts.dateStyle === 'short' ? '2-digit' : undefined);
        var monthStyle = tro.month || opts.month ||
            (opts.dateStyle === 'full' || opts.dateStyle === 'long' ? 'long'
             : opts.dateStyle === 'medium' ? 'short'
             : opts.dateStyle === 'short' ? 'numeric' : undefined);
        var dayStyle = tro.day || opts.day;
        var isLunisolar = cal === 'chinese' || cal === 'dangi';
        var eraYearValue = f.eraYear !== undefined ? f.eraYear : f.year;
        var out = [];
        var sawYear = false, sawEra = false;
        parts.forEach(function (p) {
            if (kind === 'PlainMonthDay' &&
                (p.type === 'year' || p.type === 'era' || p.type === 'relatedYear' ||
                 p.type === 'yearName' || p.type === 'hour' || p.type === 'minute' ||
                 p.type === 'second' || p.type === 'dayPeriod' || p.type === 'timeZoneName'))
                return;
            if (kind === 'PlainYearMonth' &&
                (p.type === 'day' || p.type === 'weekday' || p.type === 'hour' ||
                 p.type === 'minute' || p.type === 'second' || p.type === 'dayPeriod' ||
                 p.type === 'timeZoneName'))
                return;
            if (kind === 'PlainDate' &&
                (p.type === 'hour' || p.type === 'minute' || p.type === 'second' ||
                 p.type === 'dayPeriod' || p.type === 'timeZoneName'))
                return;
            if (p.type === 'year') {
                sawYear = true;
                if (isLunisolar) {
                    out.push({ type: 'relatedYear', value: String(f.year) });
                    var noMonthDay = !opts.month && !opts.day &&
                        opts.dateStyle !== 'full' && opts.dateStyle !== 'long' &&
                        opts.dateStyle !== 'medium' && opts.dateStyle !== 'short';
                    var isZh = typeof ro.locale === 'string' && ro.locale.split('-')[0].toLowerCase() === 'zh';
                    if (eraStyle || opts.dateStyle === 'full' || opts.dateStyle === 'long' || noMonthDay) {
                        if (isZh && noMonthDay && !eraStyle) {
                            out.push({ type: 'yearName', value: sexagenaryHanzi(f.year) });
                            out.push({ type: 'literal', value: '年' });
                        } else {
                            out.push({ type: 'literal', value: '(' });
                            out.push({ type: 'yearName', value: sexagenary(f.year) });
                            out.push({ type: 'literal', value: ')' });
                        }
                    }
                } else {
                    var yv = eraYearValue;
                    var ys = yearStyle === '2-digit'
                        ? pad2(mod(Math.abs(yv), 100)) : String(yv);
                    out.push({ type: 'year', value: ys });
                }
            } else if (p.type === 'month') {
                if (monthStyle === 'numeric' || monthStyle === '2-digit') {
                    if (cal === 'hebrew') {
                        out.push({ type: 'month', value: monthName(cal, f, 'long') });
                    } else if (isLunisolar) {
                        var pc2 = parseMonthCode(f.monthCode);
                        var mv = String(pc2.num) + (pc2.leap ? 'bis' : '');
                        if (monthStyle === '2-digit' && !pc2.leap) mv = pad2(pc2.num);
                        out.push({ type: 'month', value: mv });
                    } else {
                        out.push({ type: 'month',
                            value: monthStyle === '2-digit' ? pad2(f.month) : String(f.month) });
                    }
                } else {
                    out.push({ type: 'month', value: monthName(cal, f, monthStyle || 'long') });
                }
            } else if (p.type === 'day') {
                out.push({ type: 'day',
                    value: dayStyle === '2-digit' ? pad2(f.day) : String(f.day) });
            } else if (p.type === 'era') {
                if (f.era === undefined) {
                    if (out.length && out[out.length - 1].type === 'literal') out.pop();
                    return;
                }
                sawEra = true;
                var enames = ERA_NAMES[cal] && ERA_NAMES[cal][f.era];
                var estyle = eraStyle || 'short';
                var eval_ = enames ? enames[estyle === 'long' ? 1 : (estyle === 'narrow' ? 2 : 0)] : p.value;
                out.push({ type: 'era', value: eval_ });
            } else {
                if (!(p.type === 'literal' && p.value === '')) out.push(p);
            }
        });
        /* era handling: japanese always shows era with year; others when
           era option present (or era-only options imply default fields) */
        var wantEra = eraStyle !== undefined || (cal === 'japanese' && sawYear);
        if (wantEra && !sawEra && f.era !== undefined && kind !== 'PlainMonthDay') {
            var names = ERA_NAMES[cal] && ERA_NAMES[cal][f.era];
            var style = eraStyle || ((opts.dateStyle === 'full' || opts.dateStyle === 'long') ? 'long' : 'narrow');
            var eraValue = names ? names[style === 'long' ? 1 : (style === 'narrow' ? 2 : 0)] : f.era;
            if (!sawYear && eraStyle !== undefined) {
                /* era-only: default date fields plus era (en pattern) */
                out = [
                    { type: 'month', value: String(f.month) },
                    { type: 'literal', value: '/' },
                    { type: 'day', value: String(f.day) },
                    { type: 'literal', value: '/' },
                    { type: 'year', value: String(eraYearValue) },
                    { type: 'literal', value: ' ' },
                    { type: 'era', value: eraValue }
                ];
                if (cal === 'hebrew') {
                    out = [
                        { type: 'day', value: String(f.day) },
                        { type: 'literal', value: ' ' },
                        { type: 'month', value: monthName(cal, f, 'long') },
                        { type: 'literal', value: ' ' },
                        { type: 'year', value: String(eraYearValue) },
                        { type: 'literal', value: ' ' },
                        { type: 'era', value: eraValue }
                    ];
                }
            } else {
                out.push({ type: 'literal', value: ' ' });
                out.push({ type: 'era', value: eraValue });
            }
        }
        return out;
    }
    function partsToString(parts) {
        return parts.map(function (p) { return p.value; }).join('');
    }
    /* Resolve a format() argument to {days, time, kind, cal} */
    function formatArgument(dtf, info, value) {
        if (value === undefined) value = Date.now();
        if (isTemporalDate(value) || value instanceof NINST || value instanceof NPT) {
            var kind = value instanceof NINST ? 'Instant'
                : value instanceof NPT ? 'PlainTime' : kindOf(value);
            var objCal = kind === 'Instant' || kind === 'PlainTime' ? null : calOf(value);
            if (objCal && objCal !== 'iso8601' && objCal !== info.calendar)
                throw new RangeError('calendar mismatch: ' + objCal + ' vs ' + info.calendar);
            if (kind === 'PlainTime') return { kind: kind, obj: value };
            if (kind === 'Instant' || kind === 'ZonedDateTime') {
                var ms = value.epochMilliseconds;
                var wall = wallFromMs(dtf, ms, kind);
                /* preserve sub-second precision: epochMilliseconds alone
                   would drop micro/nanoseconds, and the wall helper only
                   reads whole seconds */
                var sub = Number(value.epochNanoseconds % 1000000000n);
                if (sub < 0) sub += 1000000000;
                wall.time.millisecond = Math.floor(sub / 1000000);
                wall.time.microsecond = Math.floor(sub / 1000) % 1000;
                wall.time.nanosecond = sub % 1000;
                return wall;
            }
            return { days: isoDaysOf(value), time: timeFieldsOf(value), kind: kind, obj: value };
        }
        var ms2 = value instanceof Date ? value.getTime() : Number(value);
        if (!Number.isFinite(ms2)) throw new RangeError('invalid time value');
        return wallFromMs(dtf, ms2, 'Date');
    }
    var wallHelperCache = new WeakMap();
    function wallFromMs(dtf, ms, kind) {
        var helper = wallHelperCache.get(dtf);
        if (!helper) {
            var ro = nativeDTF.resolvedOptions.call(dtf);
            helper = new NativeDTF('en-US', {
                timeZone: ro.timeZone || 'UTC', year: 'numeric', month: 'numeric',
                day: 'numeric', hour: 'numeric', minute: 'numeric', second: 'numeric',
                hourCycle: 'h23'
            });
            wallHelperCache.set(dtf, helper);
        }
        var parts = nativeDTF.formatToParts.call(helper, ms);
        var v = Object.create(null);
        parts.forEach(function (p) { v[p.type] = p.value; });
        var days = isoToDays(parseInt(v.year, 10), parseInt(v.month, 10), parseInt(v.day, 10));
        var msPart = ((ms % 1000) + 1000) % 1000;
        var time = {
            hour: parseInt(v.hour, 10) % 24, minute: parseInt(v.minute, 10),
            second: parseInt(v.second, 10),
            millisecond: Math.floor(msPart), microsecond: 0, nanosecond: 0
        };
        return { days: days, time: time, kind: kind, ms: ms };
    }
    function needsCalendarPath(info, value) {
        if (info.calendar !== 'gregory' && info.calendar !== 'iso8601') return true;
        if (info.options && info.options.era !== undefined) return true;
        if (isTemporalDate(value) && calOf(value) !== 'iso8601') return true;
        if (value instanceof NPMD || value instanceof NPYM) return true;
        return false;
    }
    defineMethod(NativeDTF.prototype, 'formatToParts', function (value) {
        var self = unwrapDTF(this);
        if (!dtfStore.has(self)) {
            try { nativeDTF.resolvedOptions.call(self); }
            catch (e) { throw new TypeError('incompatible receiver'); }
        }
        var info = dtfInfo(self);
        if (value instanceof NZDT) throw new TypeError('Intl.DateTimeFormat does not support Temporal.ZonedDateTime');
        if (!needsCalendarPath(info, value)) return nativeDTF.formatToParts.call(self, value);
        var arg = formatArgument(self, info, value);
        if (arg.kind === 'PlainTime') return nativeDTF.formatToParts.call(self, value);
        return calendarParts(self, info, arg.days, arg.time, arg.kind);
    }, 1);
    var formatHolder = { get format() {
        var dtf = unwrapDTF(this);
        if (!dtfStore.has(dtf)) {
            try { nativeDTF.resolvedOptions.call(dtf); }
            catch (e) { throw new TypeError('incompatible receiver'); }
        }
        var cached = boundFormatCache.get(dtf);
        if (cached) return cached;
        var bound = (value) => {
            if (value instanceof NZDT) throw new TypeError('Intl.DateTimeFormat does not support Temporal.ZonedDateTime');
            var info = dtfInfo(dtf);
            if (!needsCalendarPath(info, value)) {
                var nativeFormat = nativeDTF.format.get.call(dtf);
                return nativeFormat(value);
            }
            var arg = formatArgument(dtf, info, value);
            if (arg.kind === 'PlainTime') {
                var nf = nativeDTF.format.get.call(dtf);
                return nf(value);
            }
            return partsToString(calendarParts(dtf, info, arg.days, arg.time, arg.kind));
        };
        Object.defineProperty(bound, 'name', { value: '', configurable: true });
        boundFormatCache.set(dtf, bound);
        return bound;
    } };
    Object.defineProperty(NativeDTF.prototype, 'format', {
        get: Object.getOwnPropertyDescriptor(formatHolder, 'format').get,
        set: undefined, enumerable: false, configurable: true
    });
    function rangeKind(v) {
        if (v === undefined) return 'undefined';
        if (isTemporalDate(v) || v instanceof NINST || v instanceof NPT || v instanceof NDUR)
            return v instanceof NINST ? 'Instant' : v instanceof NPT ? 'PlainTime' : v instanceof NDUR ? 'Duration' : kindOf(v);
        return 'Date';
    }
    function checkRangeKinds(a, b) {
        if (a === undefined || b === undefined) throw new TypeError('Invalid time value');
        var ka = rangeKind(a), kb = rangeKind(b);
        var ca = ka === 'Date' ? (a instanceof Date ? a.getTime() : Number(a)) : null;
        var cb = kb === 'Date' ? (b instanceof Date ? b.getTime() : Number(b)) : null;
        if (ka !== kb) throw new TypeError('formatRange arguments must be the same Temporal type');
        if (ka === 'ZonedDateTime') throw new TypeError('Intl.DateTimeFormat does not support Temporal.ZonedDateTime');
        return [ca, cb];
    }
    defineMethod(NativeDTF.prototype, 'formatRange', function (a, b) {
        var self = unwrapDTF(this);
        if (!dtfStore.has(self)) {
            try { nativeDTF.resolvedOptions.call(self); }
            catch (e) { throw new TypeError('incompatible receiver'); }
        }
        var info = dtfInfo(self);
        if (!needsCalendarPath(info, a) && !needsCalendarPath(info, b))
            return nativeDTF.formatRange.call(self, a, b);
        checkRangeKinds(a, b);
        var pa = self.formatToParts(a), pb = self.formatToParts(b);
        var sa = partsToString(pa), sb = partsToString(pb);
        return sa === sb ? sa : sa + '\u2009\u2013\u2009' + sb;
    }, 2);
    defineMethod(NativeDTF.prototype, 'formatRangeToParts', function (a, b) {
        var self = unwrapDTF(this);
        if (!dtfStore.has(self)) {
            try { nativeDTF.resolvedOptions.call(self); }
            catch (e) { throw new TypeError('incompatible receiver'); }
        }
        var info = dtfInfo(self);
        if (!needsCalendarPath(info, a) && !needsCalendarPath(info, b))
            return nativeDTF.formatRangeToParts.call(self, a, b);
        checkRangeKinds(a, b);
        var pa = self.formatToParts(a), pb = self.formatToParts(b);
        var sa = partsToString(pa), sb = partsToString(pb);
        if (sa === sb)
            return pa.map(function (p) { return { type: p.type, value: p.value, source: 'shared' }; });
        return pa.map(function (p) { return { type: p.type, value: p.value, source: 'startRange' }; })
            .concat([{ type: 'literal', value: '\u2009\u2013\u2009', source: 'shared' }])
            .concat(pb.map(function (p) { return { type: p.type, value: p.value, source: 'endRange' }; }));
    }, 2);

    /* Temporal toLocaleString via DTF overlay */
    function formatTemporal(obj, locales, options, kind) {
        var brand = { ZonedDateTime: NZDT, PlainDate: NPD,
            PlainDateTime: NPDT, PlainYearMonth: NPYM,
            PlainMonthDay: NPMD, Instant: NINST }[kind];
        if (brand && !(obj instanceof brand))
            throw new TypeError(kind + '.prototype.toLocaleString called on incompatible receiver');
        var opts = Object.create(null);
        if (options !== undefined) {
            if (!isObjLike(options))
                throw new TypeError('options must be an object');
            Object.keys(options).forEach(function (k) { opts[k] = options[k]; });
        }
        if (kind === 'PlainMonthDay' && !(obj instanceof NPMD))
            throw new TypeError('incompatible receiver');
        if (kind === 'PlainYearMonth' && !(obj instanceof NPYM))
            throw new TypeError('incompatible receiver');
        var objCal = kind === 'Instant' ? null : calOf(obj);
        if (objCal && objCal !== 'iso8601') {
            if (opts.calendar !== undefined) {
                var oc = canonicalizeCalendar(String(opts.calendar), false);
                if (oc !== objCal)
                    throw new RangeError('calendar mismatch: ' + objCal + ' vs ' + oc);
            } else {
                var tagCal = undefined;
                var list = Array.isArray(locales) ? locales : [locales];
                for (var i = 0; i < list.length; i++) {
                    if (list[i] === undefined) continue;
                    tagCal = localeCalendarFromTag(String(list[i]));
                    if (tagCal) break;
                }
                if (tagCal) {
                    var lc = canonicalizeCalendar(tagCal, false);
                    if (lc !== objCal)
                        throw new RangeError('calendar mismatch: ' + objCal + ' vs ' + lc);
                } else if (defaultCalendarForLocale(locales) !== objCal &&
                           locales !== undefined) {
                    /* locale default calendar differs from instance calendar */
                    throw new RangeError('calendar mismatch with locale default');
                } else if (locales === undefined && objCal !== 'gregory') {
                    throw new RangeError('calendar mismatch with locale default');
                }
                opts.calendar = objCal;
            }
        }
        if ((kind === 'PlainMonthDay' || kind === 'PlainYearMonth')) {
            if (opts.dateStyle !== undefined && opts.timeStyle !== undefined)
                throw new TypeError(
                    'dateStyle and timeStyle cannot both be used for ' + kind);
            /* The instance calendar must match the formatting calendar
               exactly, including iso8601 vs the locale default. */
            var effCal;
            if (opts.calendar !== undefined)
                effCal = canonicalizeCalendar(String(opts.calendar), false);
            else {
                var list0 = Array.isArray(locales) ? locales : [locales];
                var tagCal0 = undefined;
                for (var i0 = 0; i0 < list0.length; i0++) {
                    if (list0[i0] === undefined) continue;
                    tagCal0 = localeCalendarFromTag(String(list0[i0]));
                    if (tagCal0) break;
                }
                effCal = tagCal0 ? canonicalizeCalendar(tagCal0, false)
                    : defaultCalendarForLocale(locales);
            }
            if (effCal !== objCal)
                throw new RangeError(
                    'calendar mismatch: ' + objCal + ' vs ' + effCal);
            opts.calendar = objCal;
        }
        if (kind === 'ZonedDateTime' && opts.timeZone !== undefined)
            throw new TypeError(
                'timeZone option is not allowed for ZonedDateTime');
        var hasCalOverride = opts.calendar !== undefined;
        if (!hasCalOverride && locales !== undefined) {
            var list2 = Array.isArray(locales) ? locales : [locales];
            for (var j = 0; j < list2.length; j++) {
                if (list2[j] !== undefined && localeCalendarFromTag(String(list2[j])))
                    hasCalOverride = true;
            }
        }
        if ((!objCal || objCal === 'iso8601') && !hasCalOverride && opts.era === undefined && kind !== 'ZonedDateTime') {
            var nativeTLS = nativeMethod(kind === 'Instant' ? 'Instant' : kind, 'toLocaleString');
            if (nativeTLS) return nativeTLS.call(obj, locales, options);
        }
        /* Default fields when no date/time components or styles are
           given; era/timeZoneName alone still get the defaults. */
        var hasComponents = ['weekday','year','month','day','dayPeriod','hour',
            'minute','second','fractionalSecondDigits']
            .some(function (k) { return opts[k] !== undefined; });
        if (!hasComponents && opts.dateStyle === undefined && opts.timeStyle === undefined) {
            if (kind === 'PlainDate') { opts.year = 'numeric'; opts.month = 'numeric'; opts.day = 'numeric'; }
            else if (kind === 'PlainYearMonth') { opts.year = 'numeric'; opts.month = 'numeric'; }
            else if (kind === 'PlainMonthDay') { opts.month = 'numeric'; opts.day = 'numeric'; }
            else {
                opts.year = 'numeric'; opts.month = 'numeric'; opts.day = 'numeric';
                opts.hour = 'numeric'; opts.minute = 'numeric'; opts.second = 'numeric';
            }
            if (kind === 'ZonedDateTime' && opts.timeZoneName === undefined)
                opts.timeZoneName = 'short';
        }
        if (kind === 'ZonedDateTime')
            opts.timeZone = obj.timeZoneId;
        var dtf = new DTFConstructor(locales, opts);
        /* DTF.format rejects ZonedDateTime; formatting its Instant in
           the instance zone (set above) is equivalent and keeps the
           exact nanosecond instant instead of truncating to
           epochMilliseconds. */
        return dtf.format(kind === 'ZonedDateTime' ? obj.toInstant() : obj);
    }

    /* Intl.supportedValuesOf('calendar') */
    if (typeof Intl.supportedValuesOf === 'function') {
        var nativeSVO = Intl.supportedValuesOf;
        var svoHolder = { supportedValuesOf(key) {
            if (String(key) === 'calendar') return CALENDAR_IDS.slice();
            return nativeSVO(key);
        } };
        Object.defineProperty(Intl, 'supportedValuesOf', {
            value: svoHolder.supportedValuesOf,
            writable: true, enumerable: false, configurable: true
        });
    }
    /* Intl.Locale.getCalendars */
    if (Intl.Locale && Intl.Locale.prototype.getCalendars) {
        var REGION_CALENDARS = {
            TH: ['buddhist', 'gregory'], IR: ['persian', 'gregory', 'islamic-civil', 'islamic-tbla'],
            AF: ['persian', 'gregory'], JP: ['gregory', 'japanese'],
            TW: ['gregory', 'roc', 'chinese'], HK: ['gregory', 'chinese'],
            CN: ['gregory', 'chinese'], KR: ['gregory', 'dangi'],
            SA: ['gregory', 'islamic-umalqura', 'islamic-tbla'],
            IL: ['gregory', 'hebrew'], ET: ['gregory', 'ethiopic'],
            IN: ['gregory', 'indian'], EG: ['gregory', 'coptic', 'islamic-civil'],
            NP: ['gregory'], MM: ['gregory'], KH: ['gregory', 'buddhist'],
            LA: ['gregory', 'buddhist'], LK: ['gregory', 'buddhist'],
            PK: ['gregory', 'islamic-civil', 'islamic-tbla'], BD: ['gregory', 'islamic-civil', 'islamic-tbla'],
            ID: ['gregory', 'islamic-civil', 'islamic-tbla'], MY: ['gregory', 'islamic-civil', 'islamic-tbla'],
            AE: ['gregory', 'islamic-civil', 'islamic-tbla'], QA: ['gregory', 'islamic-civil', 'islamic-tbla'],
            KW: ['gregory', 'islamic-civil', 'islamic-tbla'], OM: ['gregory', 'islamic-civil', 'islamic-tbla'],
            BH: ['gregory', 'islamic-civil', 'islamic-tbla'], JO: ['gregory', 'islamic-civil', 'islamic-tbla'],
            LB: ['gregory', 'islamic-civil', 'islamic-tbla'], SY: ['gregory', 'islamic-civil', 'islamic-tbla'],
            IQ: ['gregory', 'islamic-civil', 'islamic-tbla'], YE: ['gregory', 'islamic-civil', 'islamic-tbla'],
            DZ: ['gregory', 'islamic-civil', 'islamic-tbla'], MA: ['gregory', 'islamic-civil', 'islamic-tbla'],
            TN: ['gregory', 'islamic-civil', 'islamic-tbla'], LY: ['gregory', 'islamic-civil', 'islamic-tbla'],
            SD: ['gregory', 'islamic-civil', 'islamic-tbla']
        };
        var LANG_CALENDARS = {
            th: ['buddhist', 'gregory'], fa: ['persian', 'gregory', 'islamic-civil', 'islamic-tbla'],
            am: ['gregory', 'ethiopic'], he: ['gregory', 'hebrew'],
            ko: ['gregory', 'dangi'], ja: ['gregory', 'japanese']
        };
        defineMethod(Intl.Locale.prototype, 'getCalendars', function () {
            try { Intl.Locale.prototype.toString.call(this); }
            catch (e) { throw new TypeError('incompatible receiver'); }
            var tag = String(this);
            var tagCal = localeCalendarFromTag(tag);
            if (tagCal) {
                var c = canonicalizeCalendar(tagCal, false);
                return [c || 'gregory'];
            }
            var region = this.region;
            var tagParts = tag.toLowerCase().split('-');
            var rgIdx = tagParts.indexOf('rg'), sdIdx = tagParts.indexOf('sd');
            var rgRegion = rgIdx >= 0 && tagParts[rgIdx + 1]
                ? tagParts[rgIdx + 1].slice(0, 2).toUpperCase() : null;
            var sdRegion = sdIdx >= 0 && tagParts[sdIdx + 1]
                ? tagParts[sdIdx + 1].slice(0, 2).toUpperCase() : null;
            var lookup = null;
            if (rgRegion && REGION_CALENDARS[rgRegion]) lookup = rgRegion;
            else if (region) lookup = region;
            else if (sdRegion) lookup = sdRegion;
            else { try { var max = this.maximize(); if (max && max.region) lookup = max.region; } catch (e) {} }
            if (lookup && REGION_CALENDARS[lookup]) return REGION_CALENDARS[lookup].slice();
            var lang = this.language;
            if (lang && LANG_CALENDARS[lang]) return LANG_CALENDARS[lang].slice();
            return ['gregory'];
        }, 0);
    }
    /* Intl.DisplayNames calendar names */
    if (Intl.DisplayNames) {
        var NativeDN = Intl.DisplayNames;
        var dnStore = new WeakMap();
        var DNConstructor = function DisplayNames(locales, options) {
            if (!new.target) throw new TypeError("Constructor Intl.DisplayNames requires 'new'");
            var instance = Reflect.construct(NativeDN, [locales, options], new.target);
            dnStore.set(instance, {
                type: options && options.type, locales: locales,
                fallback: options && options.fallback
            });
            return instance;
        };
        Object.defineProperty(DNConstructor, 'name', { value: 'DisplayNames', configurable: true });
        Object.defineProperty(DNConstructor, 'length', { value: 2, configurable: true });
        Object.defineProperty(DNConstructor, 'prototype', {
            value: NativeDN.prototype, writable: false, enumerable: false, configurable: false
        });
        Object.defineProperty(NativeDN.prototype, 'constructor', {
            value: DNConstructor, writable: true, enumerable: false, configurable: true
        });
        if (NativeDN.supportedLocalesOf) {
            Object.defineProperty(DNConstructor, 'supportedLocalesOf', {
                value: NativeDN.supportedLocalesOf, writable: true,
                enumerable: false, configurable: true
            });
        }
        Object.defineProperty(Intl, 'DisplayNames', {
            value: DNConstructor, writable: true, enumerable: false, configurable: true
        });
        var nativeDNOf = NativeDN.prototype.of;
        defineMethod(NativeDN.prototype, 'of', function (code) {
            var info = dnStore.get(this);
            if (info && info.type === 'calendar' && typeof code === 'string') {
                var lower = code.toLowerCase();
                var canon = CAL_ALIASES[lower] || lower;
                if (CALENDAR_DISPLAY_NAMES[canon]) return CALENDAR_DISPLAY_NAMES[canon];
                if (lower === 'islamic' || lower === 'islamic-rgsa')
                    return 'Islamic Calendar';
                if (/^[A-Za-z0-9]{3,8}(-[A-Za-z0-9]{3,8})*$/.test(code))
                    return info.fallback === 'none' ? undefined : code;
                throw new RangeError('Invalid code ' + code + ' for Intl.DisplayNames type calendar');
            }
            return nativeDNOf.call(this, code);
        }, 1);
    }
    /* Subclassable wrappers for the native-only constructors */
    [['Instant', NINST, 1], ['Duration', NDUR, 0], ['PlainTime', NPT, 0]]
    .forEach(function (spec) {
        var name = spec[0], Native = spec[1];
        var wrapper = function () {
            if (!new.target)
                throw new TypeError("Constructor Temporal." + name + " requires 'new'");
            var obj = Reflect.construct(Native, Array.prototype.slice.call(arguments), Native);
            if (new.target !== wrapper)
                Object.setPrototypeOf(obj, new.target.prototype);
            return obj;
        };
        Object.defineProperty(wrapper, 'name', { value: name, configurable: true });
        Object.defineProperty(wrapper, 'length', { value: spec[2], configurable: true });
        Object.defineProperty(wrapper, 'prototype', {
            value: Native.prototype, writable: false, enumerable: false, configurable: false
        });
        Object.getOwnPropertyNames(Native).forEach(function (k) {
            if (k === 'length' || k === 'name' || k === 'prototype') return;
            Object.defineProperty(wrapper, k, Object.getOwnPropertyDescriptor(Native, k));
        });
        Object.defineProperty(Native.prototype, 'constructor', {
            value: wrapper, writable: true, enumerable: false, configurable: true
        });
        Object.defineProperty(T, name, {
            value: wrapper, writable: true, enumerable: false, configurable: true
        });
    });
    delete T.TimeZone; /* removed from Temporal */
    /* Temporal / Temporal.Now shape */
    Object.defineProperty(T, Symbol.toStringTag, {
        value: 'Temporal', writable: false, enumerable: false, configurable: true
    });
    if (T.Now) {
        Object.defineProperty(T.Now, Symbol.toStringTag, {
            value: 'Temporal.Now', writable: false, enumerable: false,
            configurable: true
        });
        Object.defineProperty(T, 'Now', {
            value: T.Now, writable: true, enumerable: false, configurable: true
        });
    }
    Object.defineProperty(globalThis, 'Temporal', {
        value: T, writable: true, enumerable: false, configurable: true
    });
    if (typeof js_record === 'function') js_record('Intl.calendar/Temporal.calendar', 'shim');
})();
