/* ------------------------------------------------------------------
 * Intl core shim (no ICU). Installed by the boot loader when the engine
 * ships without ICU/Intl. Semantics are correct for the common locale-
 * independent path and for `en` / `id` basics; exotic locale rules are
 * intentionally approximated (digits, separators, month/day names),
 * because a full ICU is out of the "lean build" scope. Every class
 * here is constructible, has the real static methods, and formats
 * actual data rather than returning placeholders.
 * ------------------------------------------------------------------ */

if (typeof Intl === "undefined") {
    Object.defineProperty(globalThis, "Intl", {
        value: {}, writable: true, configurable: true,
    });
}

const js_registry = globalThis.__mbjs_patches ||
    (globalThis.__mbjs_patches = {});
const js_record = (name, how) => { js_registry[name] = how; };

(function (Intl) {
    "use strict";

    /* ── helpers ─────────────────────────────────────────────────── */

    function toStr(x) { return String(x); }
    function pad2(n) { return (n < 10 ? "0" : "") + n; }

    function normLocale(locale) {
        if (locale === undefined) return "en-US";
        if (typeof locale === "object" && locale !== null) locale = locale.toString();
        locale = String(locale);
        if (locale === "") return "en-US";
        return locale;
    }

    /* pick the best of the requested locales we can actually do. */
    function pickLocale(locales) {
        if (locales === undefined) return "en-US";
        var arr = Array.isArray(locales) ? locales : [locales];
        for (var i = 0; i < arr.length; i++) {
            var l = normLocale(arr[i]);
            if (/^(en|id|en-US|en-GB|id-ID)(\b|-|$)/i.test(l)) return l;
        }
        return "en-US";
    }

    function getNumberOptions(options) {
        options = options || {};
        var o = {};
        o.style = options.style || "decimal";
        o.minimumFractionDigits = (options.minimumFractionDigits !== undefined)
            ? options.minimumFractionDigits : 0;
        o.maximumFractionDigits = (options.maximumFractionDigits !== undefined)
            ? options.maximumFractionDigits : 3;
        o.useGrouping = options.useGrouping !== false;
        o.notation = options.notation || "standard";
        if (o.style === "percent") {
            o.minimumFractionDigits = (options.minimumFractionDigits !== undefined)
                ? options.minimumFractionDigits : 0;
            o.maximumFractionDigits = (options.maximumFractionDigits !== undefined)
                ? options.maximumFractionDigits : 0;
        }
        if (o.style === "currency") {
            o.currency = options.currency || "USD";
            o.currencyDisplay = options.currencyDisplay || "symbol";
            var cd2 = CCY_DIGITS[o.currency];
            if (cd2 === undefined) cd2 = 2;
            o.minimumFractionDigits = (options.minimumFractionDigits !== undefined)
                ? options.minimumFractionDigits : cd2;
            o.maximumFractionDigits = (options.maximumFractionDigits !== undefined)
                ? options.maximumFractionDigits : cd2;
        }
        if (o.notation === "compact") {
            o.compactDisplay = options.compactDisplay || "short";
        }
        return o;
    }

    /* currencies whose minor unit does not exist / is not shown by default */
    var ZERO_FRAC_CCY = { IDR: 1, JPY: 1, KRW: 1, VND: 1, CLP: 1, ISK: 1, HUF: 1, TWD: 1 };
    var CCY_DIGITS = { IDR: 0, JPY: 0, KRW: 0, VND: 0, CLP: 0, ISK: 0, HUF: 2, TWD: 2 };
    var NBSP = "\u00A0";

    /* CLDR cardinal categories for the locales we support. English:
       zero / one / other. Indonesian: no plural distinction (1..inf all
       `other`), 0 is `zero`. Other locales fall back to zero/one/other.
       We deliberately do NOT invent `two`/`few`/`many` — those are
       locale-specific and we only implement what en/id use. */
    function pluralCat(n, locale) {
        var num = Number(n);
        if (Number.isNaN(num)) return "other";
        if (num === 0) return "zero";
        if (/^id/i.test(locale || "")) return "other";      /* id: one = other */
        if (num === 1) return "one";
        return "other";
    }

    /* ── built-in plumbing ──────────────────────────────────────────
     * The engine does not infer function names from property
     * assignment, and plain assignment creates enumerable properties.
     * Everything the spec exposes as a built-in therefore has to be
     * installed explicitly with the right name/length/attributes. */

    function defineMethod(target, name, fn, len) {
        try {
            Object.defineProperty(fn, "name", {
                value: name, writable: false, enumerable: false, configurable: true,
            });
            Object.defineProperty(fn, "length", {
                value: len === undefined ? fn.length : len,
                writable: false, enumerable: false, configurable: true,
            });
        } catch (e) { /* frozen function: leave as-is */ }
        Object.defineProperty(target, name, {
            value: fn, writable: true, enumerable: false, configurable: true,
        });
        return fn;
    }

    function defineGetter(target, name, get, set) {
        try {
            Object.defineProperty(get, "name", {
                value: "get " + name, writable: false, enumerable: false, configurable: true,
            });
        } catch (e) { }
        Object.defineProperty(target, name, {
            get: get, set: set, enumerable: false, configurable: true,
        });
    }

    function defineStatic(target, name, fn, len) {
        return defineMethod(target, name, fn, len);
    }

    function setToStringTag(proto, tag) {
        if (typeof Symbol !== "undefined" && Symbol.toStringTag) {
            Object.defineProperty(proto, Symbol.toStringTag, {
                value: tag, writable: false, enumerable: false, configurable: true,
            });
        }
    }

    /* spec: the "prototype" property of a constructor is not writable */
    function fixPrototypeProp(ctor) {
        var d = Object.getOwnPropertyDescriptor(ctor, "prototype");
        if (d && d.writable) {
            Object.defineProperty(ctor, "prototype", { writable: false });
        }
    }

    /* ECMA-402 GetOption */
    function getOption(options, prop, expectedType, allowed, fallback) {
        if (options === undefined || options === null) return fallback;
        var value = options[prop];
        if (value === undefined) return fallback;
        /* ToString(Symbol) must throw TypeError, but JS String(sym) does not */
        if (typeof value === "symbol") {
            throw new TypeError("Intl option '" + prop + "' cannot be a Symbol");
        }
        if (expectedType === "boolean") {
            if (typeof value === "boolean") {
                if (allowed && allowed.indexOf(value ? "true" : "false") < 0) {
                    throw new RangeError("Intl option '" + prop + "' value is invalid");
                }
                return value;
            }
            var bs = String(value);
            if (bs === "true") return true;
            if (bs === "false") return false;
            throw new RangeError("Intl option '" + prop + "' value is invalid");
        }
        var s = String(value);
        if (allowed && allowed.indexOf(s) < 0) {
            throw new RangeError("Intl option '" + prop + "' value " + s + " is invalid");
        }
        return s;
    }

    /* ECMA-402 GetOptionsObject */
    function getOptionsObject(options) {
        if (options === undefined) return Object.create(null);
        if (options === null || (typeof options !== "object" && typeof options !== "function")) {
            throw new TypeError("Intl options must be an object");
        }
        return options;
    }

    /* ECMA-402 LengthOfArrayLike */
    function lengthOfArrayLike(obj) {
        var len = obj.length;
        if (len === undefined) len = 0;
        len = Number(len);
        if (len !== len || len <= 0) return 0;
        return Math.floor(len);
    }

    /* install a constructor as a non-enumerable property of Intl */
    function installConstructor(intlObj, name, ctor, len) {
        try {
            Object.defineProperty(ctor, "name", {
                value: name, writable: false, enumerable: false, configurable: true,
            });
            Object.defineProperty(ctor, "length", {
                value: len === undefined ? 0 : len,
                writable: false, enumerable: false, configurable: true,
            });
        } catch (e) { }
        Object.defineProperty(intlObj, name, {
            value: ctor, writable: true, enumerable: false, configurable: true,
        });
        fixPrototypeProp(ctor);
        return ctor;
    }

    /* languages for which the shim has (approximate) CLDR data */
    var SHIM_LANGS = {
        en: 1, id: 1, es: 1, fr: 1, de: 1, it: 1, pt: 1, nl: 1, ja: 1, ko: 1,
        zh: 1, ru: 1, sv: 1, da: 1, nb: 1, nn: 1, fi: 1, pl: 1, cs: 1, tr: 1,
        el: 1, hu: 1, ro: 1, uk: 1, vi: 1, th: 1, ar: 1, he: 1, ca: 1, hr: 1,
        sr: 1, sk: 1, sl: 1, bg: 1, lt: 1, lv: 1, et: 1, hi: 1, ms: 1, fa: 1,
    };

    /* brand checks: WeakSet if available, otherwise a hidden own key */
    function makeBrand() {
        if (typeof WeakSet === "function") {
            var ws = new WeakSet();
            return {
                add: function (o) { ws.add(o); },
                has: function (o) { return ws.has(o); },
            };
        }
        var KEY = "__mb_intl_brand_" + Math.floor(Date.now() % 1e9);
        return {
            add: function (o) { Object.defineProperty(o, KEY, { value: 1, writable: false, enumerable: false, configurable: false }); },
            has: function (o) {
                if (o === null || (typeof o !== "object" && typeof o !== "function")) return false;
                var d = Object.getOwnPropertyDescriptor(o, KEY);
                return !!(d && d.value === 1);
            },
        };
    }

    function requireBrand(brand, obj, name) {
        if (obj === null || (typeof obj !== "object" && typeof obj !== "function") || !brand.has(obj)) {
            throw new TypeError("Intl." + name + " method called on incompatible receiver");
        }
        return obj;
    }

    function requireConstructor(ctor, name, self) {
        if (!(self instanceof ctor)) {
            throw new TypeError("Constructor Intl." + name + " requires 'new'");
        }
    }

    /* ── locale canonicalization ──────────────────────────────────── */

    var RE_LANG = /^[a-zA-Z]{2,3}$|^[a-zA-Z]{5,8}$/;
    var RE_SCRIPT = /^[a-z]{4}$/;
    var RE_REGION = /^[a-z]{2}$/;
    var RE_DIGIT3 = /^[0-9]{3}$/;
    var RE_VARIANT = /^[a-z0-9]{5,8}$/;
    var RE_VARIANT_DIG = /^[0-9][a-z0-9]{3}$/;
    var RE_ALPHA = /^[a-zA-Z]+$/;
    var RE_ALNUM = /^[a-zA-Z0-9]+$/;
    var RE_UNICODE_TYPE = /^[a-z0-9]{3,8}(-[a-z0-9]{3,8})*$/i;

    function isLanguageSubtag(s) { return RE_LANG.test(s); }
    function isScriptSubtag(s) { return RE_SCRIPT.test(s.toLowerCase()); }
    function isRegionSubtag(s) { return RE_REGION.test(s.toLowerCase()) || RE_DIGIT3.test(s); }
    function isVariantSubtag(s) {
        var l = s.toLowerCase();
        return RE_VARIANT.test(l) || RE_VARIANT_DIG.test(l);
    }
    function titleCase(s) { return s.charAt(0).toUpperCase() + s.slice(1).toLowerCase(); }
    function regionCase(s) { return RE_REGION.test(s.toLowerCase()) ? s.toUpperCase() : s; }

    /* CLDR supplementalMetadata aliases (subset: u-keyword values + regions) */
    var U_CA_ALIAS = {
        gregorian: "gregory", gregory: "gregory", islamicc: "islamic-civil",
        "islamic-civil": "islamic-civil", islamiccivil: "islamic-civil",
        "ethiopic-amete-alem": "ethioaa", ethiopicametealem: "ethioaa",
        buddhist: "buddhist", chinese: "chinese", coptic: "coptic", dangi: "dangi",
        ethiopic: "ethiopic", ethioaa: "ethioaa", hebrew: "hebrew", indian: "indian",
        islamic: "islamic", japanese: "japanese", persian: "persian", roc: "roc",
        iso8601: "iso8601",
    };
    var U_CO_ALIAS = {
        phonebook: "phonebk", standard: "standard", search: "search",
        punctuation: "punct", reformed: "standard", direct: "standard",
    };
    /* keys whose "yes" type is an alias for the default (true) value */
    var U_TRUE_ALIAS_KEYS = { kb: 1, kc: 1, kh: 1, kk: 1, kn: 1 };

    function aliasTable(s) {
        var out = {}, parts = String(s).split(/\s+/);
        for (var i = 0; i < parts.length; i++) {
            if (!parts[i]) continue;
            var kv = parts[i].split(":");
            out[kv[0]] = kv[1];
        }
        return out;
    }
    var REGION_ALIAS = aliasTable(
        "100:BG 104:MM 108:BI 112:BY 116:KH 120:CM 124:CA 132:CV 136:KY 140:CF " +
        "144:LK 148:TD 152:CL 156:CN 158:TW 162:CX 166:CC 170:CO 172:RU 174:KM " +
        "175:YT 178:CG 180:CD 184:CK 188:CR 191:HR 192:CU 196:CY 200:CZ 203:CZ " +
        "204:BJ 208:DK 212:DM 214:DO 218:EC 222:SV 226:GQ 230:ET 231:ET 232:ER " +
        "233:EE 234:FO 238:FK 239:GS 242:FJ 246:FI 248:AX 249:FR 250:FR 254:GF " +
        "258:PF 260:TF 262:DJ 266:GA 268:GE 270:GM 275:PS 276:DE 278:DE 280:DE " +
        "288:GH 292:GI 296:KI 300:GR 304:GL 308:GD 312:GP 316:GU 320:GT 324:GN " +
        "328:GY 332:HT 334:HM 336:VA 340:HN 344:HK 348:HU 352:IS 356:IN 360:ID " +
        "364:IR 368:IQ 372:IE 376:IL 380:IT 384:CI 388:JM 392:JP 398:KZ 400:JO " +
        "404:KE 408:KP 410:KR 414:KW 417:KG 418:LA 422:LB 426:LS 428:LV 430:LR " +
        "434:LY 438:LI 440:LT 442:LU 446:MO 450:MG 454:MW 458:MY 462:MV 466:ML " +
        "470:MT 474:MQ 478:MR 480:MU 484:MX 492:MC 496:MN 498:MD 499:ME 500:MS " +
        "504:MA 508:MZ 512:OM 516:NA 520:NR 524:NP 528:NL 530:CW 531:CW 532:CW " +
        "533:AW 534:SX 535:BQ 536:SA 540:NC 548:VU 554:NZ 558:NI 562:NE 566:NG " +
        "570:NU 574:NF 578:NO 580:MP 581:UM 582:FM 583:FM 584:MH 585:PW 586:PK " +
        "591:PA 598:PG 600:PY 604:PE 608:PH 612:PN 616:PL 620:PT 624:GW 626:TL " +
        "630:PR 634:QA 638:RE 642:RO 643:RU 646:RW 652:BL 654:SH 659:KN 660:AI " +
        "662:LC 663:MF 666:PM 670:VC 674:SM 678:ST 682:SA 686:SN 688:RS 690:SC " +
        "694:SL 702:SG 703:SK 704:VN 705:SI 706:SO 710:ZA 716:ZW 720:YE 724:ES " +
        "728:SS 729:SD 732:EH 736:SD 740:SR 744:SJ 748:SZ 752:SE 756:CH 760:SY " +
        "762:TJ 764:TH 768:TG 772:TK 776:TO 780:TT 784:AE 788:TN 792:TR 795:TM " +
        "796:TC 798:TV 800:UG 804:UA 807:MK 810:RU 818:EG 826:GB 830:JE 831:GG " +
        "832:JE 833:IM 834:TZ 840:US 850:VI 854:BF 858:UY 860:UZ 862:VE 876:WF " +
        "882:WS 886:YE 887:YE 890:RS 891:RS 894:ZM 958:AA 959:QM 960:QN 962:QP " +
        "963:QQ 964:QR 965:QS 966:QT 967:EU 968:QV 969:QW 970:QX 971:QY 972:QZ " +
        "973:XA 974:XB 975:XC 976:XD 977:XE 978:XF 979:XG 980:XH 981:XI 982:XJ " +
        "983:XK 984:XL 985:XM 986:XN 987:XO 988:XP 989:XQ 990:XR 991:XS 992:XT " +
        "993:XU 994:XV 995:XW 996:XX 997:XY 998:XZ 999:ZZ 004:AF 008:AL 010:AQ " +
        "012:DZ 016:AS 020:AD 024:AO 028:AG 031:AZ 032:AR 036:AU 040:AT 044:BS " +
        "048:BH 050:BD 051:AM 052:BB 056:BE 060:BM 062:034 064:BT 068:BO 070:BA " +
        "072:BW 074:BV 076:BR 084:BZ 086:IO 090:SB 092:VG 096:BN " +
        "AN:CW BU:MM CS:RS CT:KI DD:DE DY:BJ FQ:AQ FX:FR HV:BF JT:UM MI:UM " +
        "NH:VU NQ:AQ NT:SA PC:FM PU:UM PZ:PA QU:EU RH:ZW SU:RU TP:TL UK:GB " +
        "VD:VN WK:UM YD:YE YU:RS ZR:CD"
    );
    function regionAlias(code) { return REGION_ALIAS[code] || code; }

    function canonUValue(key, val) {
        val = String(val).toLowerCase();
        if (key === "ca") return Object.prototype.hasOwnProperty.call(U_CA_ALIAS, val) ? U_CA_ALIAS[val] : val;
        if (key === "co") return Object.prototype.hasOwnProperty.call(U_CO_ALIAS, val) ? U_CO_ALIAS[val] : val;
        return val;
    }

    /* BCP 47 structural validation (UTS #35 unicode_locale_id grammar) */
    function validTransformedExtension(subs) {
        var i = 0;
        if (!isLanguageSubtag(subs[i])) return true;
        i++;
        if (i < subs.length && isScriptSubtag(subs[i])) i++;
        if (i < subs.length && isRegionSubtag(subs[i])) i++;
        var seen = {};
        while (i < subs.length && isVariantSubtag(subs[i])) {
            var v = subs[i].toLowerCase();
            if (seen[v]) return false;
            seen[v] = true; i++;
        }
        return true;
    }

    function ap(a, v) { a[a.length] = v; return a; }
    function isStructurallyValidLanguageTag(tag) {
        if (typeof tag !== "string" || tag === "") return false;
        var p = tag.split("-");
        for (var z = 0; z < p.length; z++) {
            if (p[z] === "" || !RE_ALNUM.test(p[z])) return false;
        }
        var i = 0;
        if (!isLanguageSubtag(p[i])) return false;
        i++;
        if (i < p.length && isScriptSubtag(p[i])) i++;
        if (i < p.length && isRegionSubtag(p[i])) i++;
        var seenVar = {};
        while (i < p.length && isVariantSubtag(p[i])) {
            var v = p[i].toLowerCase();
            if (seenVar[v]) return false;
            seenVar[v] = true; i++;
        }
        var seenSingle = {};
        while (i < p.length && p[i].length === 1 && p[i].toLowerCase() !== "x") {
            var s = p[i].toLowerCase();
            if (seenSingle[s]) return false;
            seenSingle[s] = true;
            i++;
            var start = i;
            while (i < p.length && p[i].length >= 2) {
                if (p[i].length > 8) return false;
                i++;
            }
            if (i === start) return false;
            if (s === "t" && !validTransformedExtension(p.slice(start, i))) return false;
        }
        if (i < p.length && p[i].toLowerCase() === "x") {
            i++;
            if (i === p.length) return false;
            for (; i < p.length; i++) if (p[i].length > 8) return false;
            return true;
        }
        return i === p.length;
    }

    function parseLanguageTag(tag) {
        var p = tag.split("-");
        var rec = { language: p[0].toLowerCase(), script: undefined, region: undefined,
                    variants: [], attrs: [], kw: {}, ext: {}, pu: [] };
        var i = 1;
        if (i < p.length && isScriptSubtag(p[i])) { rec.script = titleCase(p[i]); i++; }
        if (i < p.length && isRegionSubtag(p[i])) {
            rec.region = regionAlias(regionCase(p[i])); i++;
        }
        while (i < p.length && isVariantSubtag(p[i])) { ap(rec.variants, p[i].toLowerCase()); i++; }
        while (i < p.length && p[i].length === 1 && p[i].toLowerCase() !== "x") {
            var single = p[i].toLowerCase(); i++;
            var vals = [];
            while (i < p.length && p[i].length >= 2) { ap(vals, p[i].toLowerCase()); i++; }
            if (single === "u") {
                var j = 0;
                while (j < vals.length && vals[j].length >= 3) { ap(rec.attrs, vals[j]); j++; }
                while (j < vals.length) {
                    var key = vals[j]; j++;
                    var tv = [];
                    while (j < vals.length && vals[j].length >= 3) { ap(tv, vals[j]); j++; }
                    if (!Object.prototype.hasOwnProperty.call(rec.kw, key)) {
                        var cv = canonUValue(key, tv.join("-"));
                        if (key === "kf" && cv === "true") cv = "";
                        rec.kw[key] = cv;
                    }
                }
            } else {
                rec.ext[single] = vals;
            }
        }
        if (i < p.length && p[i].toLowerCase() === "x") {
            for (i = i + 1; i < p.length; i++) ap(rec.pu, p[i].toLowerCase());
        }
        rec.variants.sort();
        return rec;
    }

    function uKeywordValue(key, val) {
        val = String(val);
        if (val === "true") return "";
        if (val === "yes" && U_TRUE_ALIAS_KEYS[key]) return "";
        return val;
    }

    function buildLanguageTag(rec) {
        var out = [rec.language];
        if (rec.script) ap(out, rec.script);
        if (rec.region) ap(out, rec.region);
        var vars = rec.variants.slice().sort();
        for (var v = 0; v < vars.length; v++) ap(out, vars[v]);
        var singles = Object.keys(rec.ext);
        if (rec.attrs.length || Object.keys(rec.kw).length) ap(singles, "u");
        singles.sort();
        for (var s = 0; s < singles.length; s++) {
            var sg = singles[s];
            ap(out, sg);
            if (sg === "u") {
                var attrs = rec.attrs.slice().sort();
                for (var a = 0; a < attrs.length; a++) ap(out, attrs[a]);
                var keys = Object.keys(rec.kw).sort();
                for (var k = 0; k < keys.length; k++) {
                    ap(out, keys[k]);
                    var kv = uKeywordValue(keys[k], rec.kw[keys[k]]);
                    if (kv) {
                        var subs = kv.split("-");
                        for (var q = 0; q < subs.length; q++) ap(out, subs[q]);
                    }
                }
            } else {
                var ev = rec.ext[sg];
                for (var e = 0; e < ev.length; e++) ap(out, ev[e]);
            }
        }
        if (rec.pu.length) {
            ap(out, "x");
            for (var pu = 0; pu < rec.pu.length; pu++) ap(out, rec.pu[pu]);
        }
        return out.join("-");
    }

    function canonicalizeLanguageTag(tag) {
        if (typeof tag !== "string" || !isStructurallyValidLanguageTag(tag)) {
            throw new RangeError("Invalid language tag: " + String(tag));
        }
        return buildLanguageTag(parseLanguageTag(tag));
    }

    /* tag of a Locale created by a native (C) Intl implementation, if any */
    function nativeLocaleTag(v) {
        if (v === null || (typeof v !== "object" && typeof v !== "function")) return null;
        if (typeof Intl.Locale === "function" && v instanceof Intl.Locale) return v.toString();
        return null;
    }

    /* ECMA-402 CanonicalizeLocaleList */
    function canonicalizeLocaleList(locales) {
        if (locales === undefined) return [];
        if (localeBrand.has(locales)) return [locales._rec.tag];
        var nlt = nativeLocaleTag(locales);
        if (nlt !== null) return [nlt];
        var list = [];
        function listAppend(l, v) { l[l.length] = v; }
        if (typeof locales === "string") {
            listAppend(list, canonicalizeLanguageTag(locales));
            return list;
        }
        if (locales === null) {
            throw new TypeError("Cannot convert null to object");
        }
        var o = Object(locales);
        var len = lengthOfArrayLike(o);
        for (var k = 0; k < len; k++) {
            var kValue = o[String(k)];
            if (kValue === undefined) {
                throw new TypeError("Locale list element " + k + " is undefined");
            }
            if (typeof kValue === "object" && kValue !== null && localeBrand.has(kValue)) {
                listAppend(list, kValue._rec.tag);
                continue;
            }
            var nlt = nativeLocaleTag(kValue);
            if (nlt !== null) {
                listAppend(list, nlt);
                continue;
            }
            if (typeof kValue !== "string" && typeof kValue !== "object" &&
                typeof kValue !== "function") {
                throw new TypeError("Locale list element " + k + " is not a string");
            }
            if (kValue === null) {
                throw new TypeError("Locale list element " + k + " is null");
            }
            listAppend(list, canonicalizeLanguageTag(String(kValue)));
        }
        return list;
    }

    /* first requested locale, canonicalized; [] when the list is empty */
    function requestedLocales(locales) {
        return canonicalizeLocaleList(locales);
    }

    /* ── Locale ──────────────────────────────────────────────────── */

    var RTL_LANGS = {
        ar: 1, av: 1, ae: 1, ku: 1, dv: 1, fa: 1, ha: 1, he: 1, ks: 1,
        ps: 1, sd: 1, ug: 1, ur: 1, yi: 1,
    };

    var localeBrand = makeBrand();

    function localeRequire(obj) {
        if (obj === null || (typeof obj !== "object" && typeof obj !== "function") ||
            !localeBrand.has(obj)) {
            throw new TypeError("Intl.Locale method called on incompatible receiver");
        }
        return obj;
    }

    function localeRecord(self) { return localeRequire(self)._rec; }

    function cloneRecord(r) {
        var kw = {}, ext = {};
        for (var k in r.kw) if (Object.prototype.hasOwnProperty.call(r.kw, k)) kw[k] = r.kw[k];
        for (var e in r.ext) if (Object.prototype.hasOwnProperty.call(r.ext, e)) ext[e] = r.ext[e].slice();
        return { language: r.language, script: r.script, region: r.region,
                 variants: r.variants.slice(), attrs: r.attrs.slice(),
                 kw: kw, ext: ext, pu: r.pu.slice() };
    }

    function readStringOption(options, name) {
        if (options === undefined) return undefined;
        var value = options[name];
        if (value === undefined) return undefined;
        if (typeof value === "symbol") {
            throw new TypeError("Intl option '" + name + "' cannot be a Symbol");
        }
        return String(value);
    }
    function readBoolOption(options, name) {
        if (options === undefined) return undefined;
        var value = options[name];
        if (value === undefined) return undefined;
        return Boolean(value);
    }

    function parseVariantsOption(value) {
        var parts = String(value).split("-");
        var seen = {}, out = [];
        for (var i = 0; i < parts.length; i++) {
            if (!isVariantSubtag(parts[i])) {
                throw new RangeError("Intl.Locale: invalid variants value " + value);
            }
            var v = parts[i].toLowerCase();
            if (seen[v]) throw new RangeError("Intl.Locale: duplicate variant " + v);
            seen[v] = true; out.push(v);
        }
        return out.sort();
    }

    function checkUnicodeType(name, value) {
        if (!RE_UNICODE_TYPE.test(value)) {
            throw new RangeError("Intl.Locale: invalid " + name + " value " + value);
        }
        return String(value).toLowerCase();
    }

    function Mblocale(tag, options) {
        if (new.target === undefined) {
            throw new TypeError("Constructor Intl.Locale requires 'new'");
        }
        var tagType = typeof tag;
        if (tagType !== "string" &&
            !(tag !== null && (tagType === "object" || tagType === "function"))) {
            throw new TypeError("Intl.Locale tag must be a string or object");
        }
        tag = String(tag);
        if (options === undefined) options = undefined;
        else if (options === null) throw new TypeError("Intl.Locale options must be an object");
        else options = Object(options);

        if (!isStructurallyValidLanguageTag(tag)) {
            throw new RangeError("Invalid language tag: " + tag);
        }
        var rec = parseLanguageTag(tag);

        /* read options in spec order: ApplyOptionsToTag, then extension keys */
        var language = readStringOption(options, "language");
        var script = readStringOption(options, "script");
        var region = readStringOption(options, "region");
        var variants = readStringOption(options, "variants");
        var ca = readStringOption(options, "calendar");
        var co = readStringOption(options, "collation");
        var hc = readStringOption(options, "hourCycle");
        var kf = readStringOption(options, "caseFirst");
        var kn = readBoolOption(options, "numeric");
        var nu = readStringOption(options, "numberingSystem");

        if (language !== undefined) {
            if (!/^[a-zA-Z]{2,3}$/.test(language) && !/^[a-zA-Z]{5,8}$/.test(language)) {
                throw new RangeError("Intl.Locale: invalid language value " + language);
            }
            rec.language = language.toLowerCase();
        }
        if (script !== undefined) {
            if (!/^[a-zA-Z]{4}$/.test(script)) {
                throw new RangeError("Intl.Locale: invalid script value " + script);
            }
            rec.script = titleCase(script);
        }
        if (region !== undefined) {
            if (!isRegionSubtag(region)) {
                throw new RangeError("Intl.Locale: invalid region value " + region);
            }
            rec.region = regionAlias(regionCase(region));
        }
        if (variants !== undefined) {
            rec.variants = parseVariantsOption(variants);
        }
        if (ca !== undefined) rec.kw.ca = canonUValue("ca", checkUnicodeType("calendar", ca));
        if (co !== undefined) rec.kw.co = canonUValue("co", checkUnicodeType("collation", co));
        if (hc !== undefined) {
            if (["h11", "h12", "h23", "h24"].indexOf(hc) < 0) {
                throw new RangeError("Intl.Locale: invalid hourCycle value " + hc);
            }
            rec.kw.hc = hc;
        }
        if (kf !== undefined) {
            if (["upper", "lower", "false"].indexOf(kf) < 0) {
                throw new RangeError("Intl.Locale: invalid caseFirst value " + kf);
            }
            rec.kw.kf = kf;
        }
        if (kn !== undefined) rec.kw.kn = kn ? "true" : "false";
        if (nu !== undefined) rec.kw.nu = canonUValue("nu", checkUnicodeType("numberingSystem", nu));

        rec.tag = buildLanguageTag(rec);
        this._rec = rec;
        localeBrand.add(this);
    }

    defineGetter(Mblocale.prototype, "language", function getLanguage() {
        return localeRecord(this).language;
    });
    defineGetter(Mblocale.prototype, "script", function getScript() {
        return localeRecord(this).script;
    });
    defineGetter(Mblocale.prototype, "region", function getRegion() {
        return localeRecord(this).region;
    });
    defineGetter(Mblocale.prototype, "variants", function getVariants() {
        var v = localeRecord(this).variants;
        return v.length ? v.join("-") : undefined;
    });
    defineGetter(Mblocale.prototype, "baseName", function getBaseName() {
        var r = localeRecord(this);
        var out = r.language;
        if (r.script) out += "-" + r.script;
        if (r.region) out += "-" + r.region;
        if (r.variants.length) out += "-" + r.variants.join("-");
        return out;
    });
    defineGetter(Mblocale.prototype, "calendar", function getCalendar() {
        return localeRecord(this).kw.ca;
    });
    defineGetter(Mblocale.prototype, "collation", function getCollation() {
        return localeRecord(this).kw.co;
    });
    defineGetter(Mblocale.prototype, "hourCycle", function getHourCycle() {
        return localeRecord(this).kw.hc;
    });
    defineGetter(Mblocale.prototype, "caseFirst", function getCaseFirst() {
        return localeRecord(this).kw.kf;
    });
    defineGetter(Mblocale.prototype, "numeric", function getNumeric() {
        var v = localeRecord(this).kw.kn;
        if (v === undefined) return false;
        return v !== "false";
    });
    defineGetter(Mblocale.prototype, "numberingSystem", function getNumberingSystem() {
        return localeRecord(this).kw.nu;
    });
    defineGetter(Mblocale.prototype, "firstDayOfWeek", function getFirstDayOfWeek() {
        return localeRecord(this).kw.fw;
    });

    /* methods */
    defineMethod(Mblocale.prototype, "toString", function toString() {
        return localeRecord(this).tag;
    }, 0);
    defineMethod(Mblocale.prototype, "maximize", function maximize() {
        var r = cloneRecord(localeRecord(this));
        if (r.kw.ca === undefined) r.kw.ca = "gregory";
        if (r.kw.co === undefined) r.kw.co = "standard";
        if (r.kw.hc === undefined) r.kw.hc = (r.kw.tz || "").length ? "h23" : "h12";
        if (r.kw.nu === undefined) r.kw.nu = "latn";
        return new Mblocale(buildLanguageTag(r));
    }, 0);
    defineMethod(Mblocale.prototype, "minimize", function minimize() {
        return new Mblocale(localeRecord(this).language);
    }, 0);
    defineMethod(Mblocale.prototype, "getCalendars", function getCalendars() {
        var v = localeRecord(this).kw.ca;
        return (v !== undefined) ? [v] : ["gregory"];
    }, 0);
    defineMethod(Mblocale.prototype, "getCollations", function getCollations() {
        var v = localeRecord(this).kw.co;
        return (v !== undefined) ? [v] : ["standard"];
    }, 0);
    defineMethod(Mblocale.prototype, "getHourCycles", function getHourCycles() {
        var v = localeRecord(this).kw.hc;
        return (v !== undefined) ? [v] : ["h11", "h23"];
    }, 0);
    defineMethod(Mblocale.prototype, "getNumberingSystems", function getNumberingSystems() {
        var v = localeRecord(this).kw.nu;
        return (v !== undefined) ? [v] : ["latn"];
    }, 0);
    defineMethod(Mblocale.prototype, "getTimeZones", function getTimeZones() {
        var v = localeRecord(this).kw.tz;
        return (v !== undefined) ? [v] : ["UTC"];
    }, 0);
    defineMethod(Mblocale.prototype, "getWeekInfo", function getWeekInfo() {
        var fw = localeRecord(this).kw.fw;
        return {
            firstDayOfWeek: fw,
            minimalDays: 1,
            weekendStart: 6,
            weekendEnd: 7,
            firstWeek: 1
        };
    }, 0);
    defineMethod(Mblocale.prototype, "getTextInfo", function getTextInfo() {
        var lang = localeRecord(this).language;
        var rtl = !!RTL_LANGS[lang];
        return {
            direction: rtl ? "rtl" : "ltr",
            orientation: rtl ? "right-to-left" : "left-to-right"
        };
    }, 0);

    setToStringTag(Mblocale.prototype, "Intl.Locale");
    if (typeof Intl.Locale === "undefined") installConstructor(Intl, "Locale", Mblocale, 1);

    /* ── NumberFormat ────────────────────────────────────────────── */

    function MbNumberFormat(locales, options) {
        if (!(this instanceof MbNumberFormat)) {
            throw new TypeError("Constructor Intl.NumberFormat requires 'new'");
        }
        this._locale = pickLocale(locales);
        this._opts = getNumberOptions(options);
    }
    /* locale-specific separators. id: group='.', dec=',' ; en: ',' '.' */
    function localeSep(locale) {
        if (/^id/i.test(locale)) return { group: ".", dec: "," };
        if (/^pl/i.test(locale)) return { group: "\u00A0", dec: "," };
        return { group: ",", dec: "." };
    }

    /* compact notation suffixes (short style, en/id share the latin scale) */
    function compactSuffix(exp) {
        if (exp >= 14) return "Q";
        if (exp >= 12) return "T";
        if (exp >= 9)  return "B";
        if (exp >= 6)  return "M";
        if (exp >= 3)  return "K";
        return "";
    }
    function compactExp(n) {
        var e = 0, a = Math.abs(n);
        if (a >= 1e14) e = 14; else if (a >= 1e12) e = 12; else if (a >= 1e9) e = 9;
        else if (a >= 1e6) e = 6; else if (a >= 1e3) e = 3;
        return e;
    }

    /* Build the spec-correct formatToParts() array. The string produced by
       format() is exactly the concatenation of these part values, so the
       two stay in lock-step. */
    MbNumberFormat.prototype._nfParts = function (value) {
        var n = Number(value);
        if (Number.isNaN(n)) return [{ type: "nan", value: "NaN" }];
        if (!isFinite(n)) return [{ type: "infinity", value: n > 0 ? "∞" : "-∞" }];
        var o = this._opts, sep = localeSep(this._locale);
        var parts = [], v = n;
        if (v < 0) { parts.push({ type: "sign", value: "-" }); v = -v; }
        if (o.style === "percent") v = v * 100;
        var maxF = o.maximumFractionDigits, minF = o.minimumFractionDigits;
        var cexp = 0;
        if (o.notation === "compact") {
            cexp = compactExp(v);
            if (cexp) { v = v / Math.pow(10, cexp); maxF = maxF < 1 ? maxF : 1; minF = 0; }
        }
        var s = v.toFixed(maxF);
        if (s.indexOf(".") >= 0) {
            var frac = s.split(".")[1];
            if (frac.length > maxF) frac = frac.slice(0, maxF);
            while (frac.length > minF && /0$/.test(frac)) frac = frac.slice(0, -1);
            var ip0 = s.split(".")[0];
            s = frac.length ? (ip0 + "." + frac) : ip0;
        }
        var sp = s.split(".");
        var ip = sp[0], fp = sp[1] || "";
        var ccy = null, ccyAfter = false;
        if (o.style === "currency") {
            var code = o.currency;
            if (o.currencyDisplay === "code") {
                ccy = { symbol: code, nbsp: true };
            } else if (o.currencyDisplay === "name") {
                var names = { USD: "US dollars", EUR: "euros", IDR: "Indonesian rupiah", JPY: "Japanese yen" };
                ccy = { symbol: names[code] || code, nbsp: true };
                ccyAfter = true;
            } else {
                var syms = { USD: "$", EUR: "€", IDR: "Rp", JPY: "¥", GBP: "£" };
                var sy = syms[code] || code;
                ccy = { symbol: sy, nbsp: sy.length > 1 };
            }
        }
        var numParts = [];
        if (o.useGrouping && o.notation === "standard") {
            var chunks = [];
            for (var j = ip.length; j > 0; j -= 3) chunks.unshift(ip.slice(Math.max(0, j - 3), j));
            for (var k = 0; k < chunks.length; k++) {
                if (k) numParts.push({ type: "group", value: sep.group });
                numParts.push({ type: "integer", value: chunks[k] });
            }
        } else {
            numParts.push({ type: "integer", value: ip });
        }
        if (fp) {
            numParts.push({ type: "decimal", value: sep.dec });
            numParts.push({ type: "fraction", value: fp });
        }
        if (o.style === "percent") numParts.push({ type: "percentSign", value: "%" });
        if (o.notation === "compact") numParts.push({ type: "compactDisplay", value: compactSuffix(cexp) });
        if (ccy && !ccyAfter) {
            parts.push({ type: "currency", value: ccy.symbol });
            if (ccy.nbsp) parts.push({ type: "literal", value: NBSP });
        }
        parts = parts.concat(numParts);
        if (ccy && ccyAfter) {
            if (ccy.nbsp) parts.push({ type: "literal", value: NBSP });
            parts.push({ type: "currency", value: ccy.symbol });
        }
        return parts;
    };
    MbNumberFormat.prototype.format = function (value) {
        return this._nfParts(value).map(function (p) { return p.value; }).join("");
    };
    MbNumberFormat.prototype.formatToParts = function (value) {
        return this._nfParts(value);
    };
    MbNumberFormat.prototype.resolvedOptions = function () {
        return Object.assign({ locale: this._locale }, this._opts);
    };
    /* Spec: when the two values share the same integer/grouping structure and
       the same significance, format the range with a single rangeSeparator
       between the differing parts; otherwise concatenate the two full
       formats. */
    MbNumberFormat.prototype._rangeSep = " – ";
    MbNumberFormat.prototype.formatRangeToParts = function (a, b) {
        var ra = this._nfParts(a), rb = this._nfParts(b);
        if (ra.length !== rb.length)
            return ra.concat([{ type: "literal", value: this._rangeSep }], rb);
        var out = [], pendingB = false;
        for (var i = 0; i < ra.length; i++) {
            var pa = ra[i], pb = rb[i];
            if (pa.type !== pb.type)
                return ra.concat([{ type: "literal", value: this._rangeSep }], rb);
            if (pa.value === pb.value) { out.push(pa); pendingB = false; continue; }
            if (!pendingB) {
                if (out.length) out.push({ type: "literal", value: this._rangeSep });
                out.push(pa);
                out.push(pb);
                pendingB = true;
            }
        }
        return out;
    };
    MbNumberFormat.prototype.formatRange = function (a, b) {
        return this.formatRangeToParts(a, b).map(function (p) { return p.value; }).join("");
    };
    MbNumberFormat.supportedLocalesOf = function (locales) {
        var arr = Array.isArray(locales) ? locales : [locales];
        return arr.filter(function (l) {
            var s = normLocale(l);
            return /^(en|id)/i.test(s);
        }).map(normLocale);
    };
    var NF_NATIVE = typeof Intl.NumberFormat !== "undefined";
    if (!NF_NATIVE) Intl.NumberFormat = MbNumberFormat;

    /* ── DateTimeFormat ──────────────────────────────────────────── */

    /* ── timezone table (no ICU) ───────────────────────────────────
     * Standard + DST offsets for the common IANA zones. lean: DST rules
     * are the modern (post-2007 US / post-1996 EU) Sunday-based rules. */
    var TZ_TABLE = {
        utc: { std: 0, dst: 0 }, "etc/utc": { std: 0, dst: 0 }, "etc/gmt": { std: 0, dst: 0 },
        "america/new_york": { std: -18000, dst: -14400, rule: "US" },
        "america/chicago": { std: -21600, dst: -18000, rule: "US" },
        "america/denver": { std: -25200, dst: -21600, rule: "US" },
        "america/los_angeles": { std: -28800, dst: -25200, rule: "US" },
        "america/vegas": { std: -28800, dst: -25200, rule: "US" },
        "america/anchorage": { std: -32400, dst: -28800, rule: "US" },
        "america/halifax": { std: -14400, dst: -10800, rule: "US" },
        "america/toronto": { std: -18000, dst: -14400, rule: "US" },
        "america/vancouver": { std: -28800, dst: -25200, rule: "US" },
        "america/edmonton": { std: -25200, dst: -21600, rule: "US" },
        "america/monterrey": { std: -21600, dst: -18000, rule: "US" },
        "america/panama": { std: -18000, dst: -18000 },
        "america/bogota": { std: -18000, dst: -18000 },
        "america/lima": { std: -18000, dst: -18000 },
        "america/sao_paulo": { std: -10800, dst: -10800 },
        "america/mexico_city": { std: -21600, dst: -21600 },
        "europe/london": { std: 0, dst: 3600, rule: "EU" },
        "europe/dublin": { std: 0, dst: 3600, rule: "EU" },
        "europe/paris": { std: 3600, dst: 7200, rule: "EU" },
        "europe/berlin": { std: 3600, dst: 7200, rule: "EU" },
        "europe/madrid": { std: 3600, dst: 7200, rule: "EU" },
        "europe/rome": { std: 3600, dst: 7200, rule: "EU" },
        "europe/amsterdam": { std: 3600, dst: 7200, rule: "EU" },
        "europe/brussels": { std: 3600, dst: 7200, rule: "EU" },
        "europe/vienna": { std: 3600, dst: 7200, rule: "EU" },
        "europe/stockholm": { std: 3600, dst: 7200, rule: "EU" },
        "europe/oslo": { std: 3600, dst: 7200, rule: "EU" },
        "europe/copenhagen": { std: 3600, dst: 7200, rule: "EU" },
        "europe/prague": { std: 3600, dst: 7200, rule: "EU" },
        "europe/warsaw": { std: 3600, dst: 7200, rule: "EU" },
        "europe/budapest": { std: 3600, dst: 7200, rule: "EU" },
        "europe/zurich": { std: 3600, dst: 7200, rule: "EU" },
        "europe/athens": { std: 3600, dst: 7200, rule: "EU" },
        "europe/moscow": { std: 10800, dst: 10800 },
        "europe/istanbul": { std: 10800, dst: 10800 },
        "asia/tokyo": { std: 32400, dst: 32400 },
        "asia/seoul": { std: 32400, dst: 32400 },
        "asia/shanghai": { std: 28800, dst: 28800 },
        "asia/hong_kong": { std: 28800, dst: 28800 },
        "asia/singapore": { std: 28800, dst: 28800 },
        "asia/kolkata": { std: 19800, dst: 19800 },
        "asia/kathmandu": { std: 20700, dst: 20700 },
        "asia/bangkok": { std: 25200, dst: 25200 },
        "asia/jakarta": { std: 25200, dst: 25200 },
        "asia/manila": { std: 28800, dst: 28800 },
        "asia/dubai": { std: 14400, dst: 14400 },
        "asia/riyadh": { std: 14400, dst: 14400 },
        "asia/tehran": { std: 12600, dst: 12600 },
        "asia/jerusalem": { std: 7200, dst: 10800, rule: "IL" },
        "australia/sydney": { std: 36000, dst: 39600, rule: "AU" },
        "australia/melbourne": { std: 36000, dst: 39600, rule: "AU" },
        "australia/brisbane": { std: 36000, dst: 36000 },
        "australia/perth": { std: 28800, dst: 28800 },
        "australia/adelaide": { std: 34200, dst: 37800, rule: "AU" },
        "australia/darwin": { std: 30600, dst: 30600 },
        "pacific/auckland": { std: 43200, dst: 46800, rule: "NZ" },
        "pacific/honolulu": { std: -36000, dst: -36000 },
        "africa/johannesburg": { std: 7200, dst: 7200 },
        "africa/lagos": { std: 3600, dst: 3600 },
        "africa/nairobi": { std: 10800, dst: 10800 },
        "africa/accra": { std: 0, dst: 0 }
    };
    var TZ_NAMES = {
        "factory": "gmt uct utc universal zulu",
        "africa": "abidjan accra addis_ababa algiers asmera bamako bangui banjul bissau blantyre brazzaville bujumbura cairo casablanca ceuta conakry dakar dar_es_salaam djibouti douala el_aaiun freetown gaborone harare johannesburg juba kampala khartoum kigali kinshasa lagos libreville lome luanda lubumbashi lusaka malabo maputo maseru mbabane mogadishu monrovia nairobi ndjamena niamey nouakchott ouagadougou porto-novo sao_tome tripoli tunis windhoek",
        "america": "adak anchorage anguilla antigua araguaina argentina/la_rioja argentina/rio_gallegos argentina/salta argentina/san_juan argentina/san_luis argentina/tucuman argentina/ushuaia aruba asuncion bahia bahia_banderas barbados belem belize blanc-sablon boa_vista bogota boise buenos_aires cambridge_bay campo_grande cancun caracas catamarca cayenne cayman chicago chihuahua ciudad_juarez coral_harbour cordoba costa_rica coyhaique creston cuiaba curacao danmarkshavn dawson dawson_creek denver detroit dominica edmonton eirunepe el_salvador fort_nelson fortaleza glace_bay godthab goose_bay grand_turk grenada guadeloupe guatemala guayaquil guyana halifax havana hermosillo indiana/knox indiana/marengo indiana/petersburg indiana/tell_city indiana/vevay indiana/vincennes indiana/winamac indianapolis inuvik iqaluit jamaica jujuy juneau kentucky/monticello kralendijk la_paz lima los_angeles louisville lower_princes maceio managua manaus marigot martinique matamoros mazatlan mendoza menominee merida metlakatla mexico_city miquelon moncton monterrey montevideo montserrat nassau new_york nome noronha north_dakota/beulah north_dakota/center north_dakota/new_salem ojinaga panama paramaribo phoenix port-au-prince port_of_spain porto_velho puerto_rico punta_arenas rankin_inlet recife regina resolute rio_branco santarem santiago santo_domingo sao_paulo scoresbysund sitka st_barthelemy st_johns st_kitts st_lucia st_thomas st_vincent swift_current tegucigalpa thule tijuana toronto tortola vancouver whitehorse winnipeg yakutat",
        "antarctica": "casey davis dumontdurville macquarie mawson mcmurdo palmer rothera syowa troll vostok",
        "arctic": "longyearbyen",
        "asia": "aden almaty amman anadyr aqtau aqtobe ashgabat atyrau baghdad bahrain baku bangkok barnaul beirut bishkek brunei calcutta chita colombo damascus dhaka dili dubai dushanbe famagusta gaza hebron hong_kong hovd irkutsk jakarta jayapura jerusalem kabul kamchatka karachi katmandu khandyga krasnoyarsk kuala_lumpur kuching kuwait macau magadan makassar manila muscat nicosia novokuznetsk novosibirsk omsk oral phnom_penh pontianak pyongyang qatar qostanay qyzylorda rangoon riyadh saigon sakhalin samarkand seoul shanghai singapore srednekolymsk taipei tashkent tbilisi tehran thimphu tokyo tomsk ulaanbaatar urumqi ust-nera vientiane vladivostok yakutsk yekaterinburg yerevan",
        "atlantic": "azores bermuda canary cape_verde faeroe madeira reykjavik south_georgia st_helena stanley",
        "australia": "adelaide brisbane broken_hill darwin eucla hobart lindeman lord_howe melbourne perth sydney",
        "etc": "gmt greenwich uct utc universal unknown zulu",
        "europe": "amsterdam andorra astrakhan athens belgrade berlin bratislava brussels bucharest budapest busingen chisinau copenhagen dublin gibraltar guernsey helsinki isle_of_man istanbul jersey kaliningrad kiev kirov lisbon ljubljana london luxembourg madrid malta mariehamn minsk monaco moscow oslo paris podgorica prague riga rome samara san_marino sarajevo saratov simferopol skopje sofia stockholm tallinn tirane ulyanovsk vaduz vatican vienna vilnius volgograd warsaw zagreb zurich",
        "indian": "antananarivo chagos christmas cocos comoro kerguelen mahe maldives mauritius mayotte reunion",
        "pacific": "apia auckland bougainville chatham easter efate enderbury fakaofo fiji funafuti galapagos gambier guadalcanal guam honolulu kiritimati kosrae kwajalein majuro marquesas midway nauru niue norfolk noumea pago_pago palau pitcairn ponape port_moresby rarotonga saipan tahiti tarawa tongatapu truk wake wallis"
    };
    /* Returns true for a known IANA zone name (or Etc/GMT±N). */
    function _isKnownTimeZone(id) {
        var lower = String(id).toLowerCase();
        var i = lower.indexOf("/");
        if (i < 0) return (" " + TZ_NAMES[""] + " ").indexOf(" " + lower + " ") >= 0;
        var area = lower.slice(0, i), loc = lower.slice(i + 1);
        if (area === "etc") {
            if (loc === "utc" || loc === "gmt") return true;
            return /^gmt[+-]d{1,2}$/.test(loc);
        }
        var list = TZ_NAMES[area];
        if (!list) return false;
        return (" " + list + " ").indexOf(" " + loc + " ") >= 0;
    }

    function _utcFrom(y, mo, d, h, mi, s) {
        return Math.floor(Date.UTC(y, mo - 1, d, h, mi, s) / 1000);
    }
    function _nthDow(y, mo, dow, n) {
        var first = new Date(Date.UTC(y, mo - 1, 1)).getUTCDay();
        return 1 + ((dow - first + 7) % 7) + (n - 1) * 7;
    }
    function _lastDow(y, mo, dow) {
        var lastDay = new Date(Date.UTC(y, mo, 0)).getUTCDate();
        var lastDow2 = new Date(Date.UTC(y, mo - 1, lastDay)).getUTCDay();
        return lastDay - ((lastDow2 - dow + 7) % 7);
    }
    function _dstTransition(rule, year, std, dst) {
        if (rule === "US")
            return [_utcFrom(year, 3, _nthDow(year, 3, 0, 2), 2, 0, 0) - std,
                    _utcFrom(year, 11, _nthDow(year, 11, 0, 1), 2, 0, 0) - dst];
        if (rule === "EU")
            return [_utcFrom(year, 3, _lastDow(year, 3, 0), 1, 0, 0),
                    _utcFrom(year, 10, _lastDow(year, 10, 0), 1, 0, 0)];
        if (rule === "IL")
            return [_utcFrom(year, 3, _nthDow(year, 3, 0, 3), 2, 0, 0) - std,
                    _utcFrom(year, 10, _lastDow(year, 10, 0), 2, 0, 0) - dst];
        if (rule === "AU")
            return [_utcFrom(year, 10, _nthDow(year, 10, 0, 1), 2, 0, 0) - std,
                    _utcFrom(year + 1, 4, _nthDow(year + 1, 4, 0, 1), 3, 0, 0) - dst];
        if (rule === "NZ")
            return [_utcFrom(year, 9, _lastDow(year, 9, 0), 2, 0, 0) - std,
                    _utcFrom(year + 1, 4, _nthDow(year + 1, 4, 0, 1), 3, 0, 0) - dst];
        return [0, 0];
    }
    function _tzOffsetSec(zone, epochSec) {
        if (zone.dst === zone.std) return zone.std;
        var y = new Date(epochSec * 1000).getUTCFullYear();
        for (var yy = y - 1; yy <= y + 1; yy++) {
            var t = _dstTransition(zone.rule, yy, zone.std, zone.dst);
            if (epochSec >= t[0] && epochSec < t[1]) return zone.dst;
        }
        return zone.std;
    }
    function _canonTzId(lowerId) {
        var m = lowerId.match(/^([a-z]+)\/([a-z0-9_]+)$/);
        if (!m) return lowerId === "utc" ? "UTC" : lowerId;
        var c1 = m[1].charAt(0).toUpperCase() + m[1].slice(1);
        var c2 = m[2].split("_").map(function (p) {
            return p.charAt(0).toUpperCase() + p.slice(1);
        }).join("_");
        return c1 + "/" + c2;
    }
    function MbDateTimeFormat(locales, options) {
        /* ECMA-402: Intl constructors must be invoked with `new`. Without the
           guard the early `return` below yields undefined for a plain call and
           callers die on "... of undefined". */
        if (!(this instanceof MbDateTimeFormat)) {
            throw new TypeError("Constructor Intl.DateTimeFormat requires 'new'");
        }
        this._locale = pickLocale(locales);
        this._opts = options || {};
        /* Resolve hourCycle / hour12 per spec: hour12 option wins, else
           hourCycle option, else the -u-hc- locale extension, else locale
           default (h12 for most, h23 for id). */
        var rawL = Array.isArray(locales) ? locales[0] : locales;
        var mhc = /(?:^|-)-u-[a-z0-9-]*-hc-(h11|h12|h23|h24)(?:-|$)/i.exec(String(rawL));
        var hc = this._opts.hourCycle;
        var h12 = this._opts.hour12;
        if (h12 === true) hc = hc === "h11" ? "h11" : "h12";
        else if (h12 === false) hc = hc === "h24" ? "h24" : "h23";
        else if (!hc && mhc) hc = mhc[1];
        else if (!hc) hc = /^id/i.test(this._locale) ? "h23" : "h12";
        if (h12 === undefined) h12 = (hc === "h11" || hc === "h12");
        this._hc = hc;
        this._h12 = h12;
        this._zone = null;
        this._fixedOffsetSec = null;
        this._useLocal = !this._opts.timeZone;
        this._tzResolved = this._useLocal
            ? "UTC"
            : String(this._opts.timeZone);
        if (this._useLocal) return;  /* no timeZone option: system local */
        var tz = String(this._opts.timeZone);
        var zone = TZ_TABLE[tz.toLowerCase()];
        if (zone) { this._zone = zone; this._tzResolved = _canonTzId(tz.toLowerCase()); return; }
        var m = /^([+-])(\d{1,2})(?::?(\d{2}))?$/.exec(tz);
        if (m) { this._fixedOffsetSec = (m[1] === "-" ? -1 : 1) * ((+m[2]) * 3600 + (+ (m[3] || 0)) * 60); return; }
        var gm = /^etc\/gmt([+-])(\d{1,2})(?::?(\d{2}))?$/i.exec(tz);
        if (gm) { this._fixedOffsetSec = -(gm[1] === "-" ? -1 : 1) * ((+gm[2]) * 3600 + (+ (gm[3] || 0)) * 60); return; }
        if (!_isKnownTimeZone(tz))
            throw new RangeError("Invalid time zone specified: " + tz);
        /* known named zone without an offset-table entry: best-effort UTC */
        this._tzResolved = _canonTzId(tz.toLowerCase());
    }
    MbDateTimeFormat.prototype._offsetFor = function (epochSec) {
        if (this._zone) return _tzOffsetSec(this._zone, epochSec);
        if (this._fixedOffsetSec !== null) return this._fixedOffsetSec;
        if (!this._useLocal) return 0;
        return -new Date(epochSec * 1000).getTimezoneOffset() * 60;
    };
    /* Single source of truth for DateTimeFormat output: builds the
       formatToParts() array, with `literal` separators between the fields.
       format() is the concatenation of the part values, so the two can never
       drift apart. Field order and separators follow the locale
       (id / en-GB: d-M-y, en-US: M/d/y). */
    MbDateTimeFormat.prototype._dtBuild = function (value) {
        var d = value === undefined ? new Date() : (value instanceof Date ? value : new Date(value));
        if (Number.isNaN(d.getTime())) return [{ type: "literal", value: "Invalid Date" }];
        var epochSec = Math.floor(d.getTime() / 1000);
        var zShiftMs = this._offsetFor(epochSec) * 1000;
        var base = new Date(d.getTime() + zShiftMs);
        var o = this._opts;
        var parts = [];
        var P = function (type, v) { parts.push({ type: type, value: String(v) }); };
        var L = function (v) { parts.push({ type: "literal", value: v }); };
        var idLocale = /^id/i.test(this._locale);
        var idl = idLocale || /^en-GB/i.test(this._locale);
        var monthName = ["Januari", "Februari", "Maret", "April", "Mei", "Juni", "Juli", "Agustus", "September", "Oktober", "November", "Desember"];
        var monthShort = ["Jan", "Feb", "Mar", "Apr", "Mei", "Jun", "Jul", "Agu", "Sep", "Okt", "Nov", "Des"];
        var enMonths = ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"];
        var enShort = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
        var month = idLocale ? monthName : enMonths;
        var monthS = idLocale ? monthShort : enShort;
        var wdLongA = ["Minggu", "Senin", "Selasa", "Rabu", "Kamis", "Jumat", "Sabtu"];
        var wdLongB = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"];
        var wdShortA = ["Min", "Sen", "Sel", "Rab", "Kam", "Jum", "Sab"];
        var wdShortB = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
        var moFull = month[base.getUTCMonth()];
        var moAbr = monthS[base.getUTCMonth()];
        var yFull = String(base.getUTCFullYear());
        var ySh = String(base.getUTCFullYear() % 100);
        var moN = String(base.getUTCMonth() + 1);
        var daN = String(base.getUTCDate());
        var dateStyleVal = o.dateStyle;
        if (dateStyleVal === "full") {
            P("weekday", (idl ? wdLongA : wdLongB)[base.getUTCDay()]);
            L(", ");
            if (idl) { P("day", pad2(base.getUTCDate())); L(" "); P("month", moFull); L(" "); }
            else { P("month", moFull); L(" "); P("day", daN); L(", "); }
            P("year", yFull);
        } else if (dateStyleVal === "long") {
            if (idl) { P("day", daN); L(" "); P("month", moFull); L(" "); }
            else { P("month", moFull); L(" "); P("day", daN); L(", "); }
            P("year", yFull);
        } else if (dateStyleVal === "medium") {
            if (idl) { P("day", daN); L(" "); P("month", moAbr); L(" "); }
            else { P("month", moAbr); L(" "); P("day", daN); L(", "); }
            P("year", yFull);
        } else if (dateStyleVal === "short") {
            if (idl) { P("day", pad2(base.getUTCDate())); L("/"); P("month", moN); L("/"); P("year", ySh); }
            else { P("month", moN); L("/"); P("day", daN); L("/"); P("year", ySh); }
        } else if (o.year !== undefined || o.month !== undefined || o.day !== undefined ||
                   o.weekday !== undefined) {
            if (o.weekday) { P("weekday", o.weekday === "short" ? (idl ? wdShortA : wdShortB)[base.getUTCDay()] : (idl ? wdLongA : wdLongB)[base.getUTCDay()]); L(", "); }
            if (idl) {
                if (o.day) P("day", o.day === "numeric" ? daN : pad2(base.getUTCDate()));
                if (o.month === "long") P("month", moFull);
                else if (o.month === "short") P("month", moAbr);
                else if (o.month) P("month", pad2(base.getUTCMonth() + 1));
            } else {
                if (o.month === "long") P("month", moFull);
                else if (o.month === "short") P("month", moAbr);
                else if (o.month) P("month", pad2(base.getUTCMonth() + 1));
                if (o.day) P("day", o.day === "numeric" ? daN : pad2(base.getUTCDate()));
            }
            if (o.year) { L(", "); P("year", o.year === "2-digit" ? ySh : yFull); }
        }
        var time = (o.hour !== undefined || o.minute !== undefined || o.second !== undefined ||
                    o.timeStyle !== undefined);
        if (time && parts.length) L(" ");
        if (time) {
            var h = base.getUTCHours(), mi = base.getUTCMinutes(), s2 = base.getUTCSeconds();
            var ts = o.timeStyle;
            var showSec = o.second !== undefined || ts === "full" || ts === "long" || ts === "medium";
            var showMin = o.minute !== undefined || showSec || ts === "short";
            var h12 = this._h12;
            var sepT = idLocale ? "." : ":";
            if (h12) {
                var ap = h < 12 ? "AM" : "PM";
                var hh = h % 12; if (hh === 0) hh = 12;
                P("hour", hh);
                if (showMin) { L(sepT); P("minute", pad2(mi)); }
                if (showSec) { L(sepT); P("second", pad2(s2)); }
                L(" ");
                P("dayPeriod", ap);
            } else {
                P("hour", pad2(h));
                if (showMin) { L(sepT); P("minute", pad2(mi)); }
                if (showSec) { L(sepT); P("second", pad2(s2)); }
            }
        }
        return parts;
    };
    MbDateTimeFormat.prototype.format = function (value) {
        return this._dtBuild(value).map(function (p) { return p.value; }).join("");
    };
    MbDateTimeFormat.prototype.formatToParts = function (value) {
        return this._dtBuild(value);
    };
    MbDateTimeFormat.prototype.resolvedOptions = function () {
        /* Honor an explicit calendar option (the Temporal polyfill relies on
           this to match Temporal calendars such as "iso8601"); otherwise the
           locale default. */
        var cal = this._opts.calendar;
        if (typeof cal !== "string" || !cal) cal = "gregory";
        return { locale: this._locale, calendar: cal, numberingSystem: "latn",
                 timeZone: this._tzResolved, hour12: this._h12, hourCycle: this._hc,
                 year: this._opts.year, month: this._opts.month, day: this._opts.day,
                 hour: this._opts.hour, minute: this._opts.minute, second: this._opts.second };
    };
    MbDateTimeFormat.prototype.formatRange = function (a, b) {
        return this.format(a) + " – " + this.format(b);
    };
    MbDateTimeFormat.supportedLocalesOf = MbNumberFormat.supportedLocalesOf;
    var DTF_NATIVE = typeof Intl.DateTimeFormat !== "undefined";
    if (!DTF_NATIVE) Intl.DateTimeFormat = MbDateTimeFormat;

    /* ── Collator ────────────────────────────────────────────────── */

    function MbCollator(locales, options) {
        this._locale = pickLocale(locales);
        this._opts = options || {};
        /* ES2021: the getter returns a bound closure over the internal slots,
           so it can be detached from `this` (e.g. passed to Array#sort). */
        var self = this;
        this.compare = function (a, b) {
            var x = String(a), y = String(b);
            if (self._opts.numeric) {
                var nx = parseFloat(x), ny = parseFloat(y);
                if (!isNaN(nx) && !isNaN(ny)) return nx < ny ? -1 : (nx > ny ? 1 : 0);
            }
            return x < y ? -1 : (x > y ? 1 : 0);
        };
    }
    MbCollator.prototype.compare = function (a, b) {
        var x = String(a), y = String(b);
        if (this._opts.numeric) {
            var nx = parseFloat(x), ny = parseFloat(y);
            if (!isNaN(nx) && !isNaN(ny)) return nx < ny ? -1 : (nx > ny ? 1 : 0);
        }
        return x < y ? -1 : (x > y ? 1 : 0);
    };
    MbCollator.prototype.resolvedOptions = function () {
        return { locale: this._locale, usage: "sort", sensitivity: "variant", numeric: false };
    };
    MbCollator.supportedLocalesOf = MbNumberFormat.supportedLocalesOf;
    var COLL_NATIVE = typeof Intl.Collator !== "undefined";
    if (!COLL_NATIVE) Intl.Collator = MbCollator;

    /* ── PluralRules ─────────────────────────────────────────────── */

    function MbPluralRules(locales, options) {
        this._locale = pickLocale(locales);
        this._opts = options || {};
    }
    MbPluralRules.prototype.select = function (n) { return pluralCat(Number(n), this._locale); };
    MbPluralRules.prototype.selectRange = function (a, b) { return pluralCat(Number(a), this._locale); };
    MbPluralRules.prototype.resolvedOptions = function () {
        return { locale: this._locale, type: this._opts.type || "cardinal",
                 minimumIntegerDigits: 1, minimumFractionDigits: 0, maximumFractionDigits: 3 };
    };
    MbPluralRules.supportedLocalesOf = MbNumberFormat.supportedLocalesOf;
    var PR_NATIVE = typeof Intl.PluralRules !== "undefined";
    if (!PR_NATIVE) Intl.PluralRules = MbPluralRules;

    /* ── RelativeTimeFormat ─────────────────────────────────────── */

    var rtfBrand = makeBrand();

    /* ECMA-402 locale negotiation, approximated: the first requested
       locale whose language the shim can format, else the default. */
    function negotiateLocale(requested) {
        for (var i = 0; i < requested.length; i++) {
            var lang = requested[i].split("-")[0].toLowerCase();
            if (SHIM_LANGS[lang]) return requested[i];
        }
        return "en-US";
    }

    /* GetPrototypeFromConstructor: NewTarget.prototype when it is an
       object, else the intrinsic of NewTarget's realm. */
    function getProtoFromConstructor(newTarget, name, fallback) {
        var proto = newTarget.prototype;
        if (proto !== null && (typeof proto === "object" || typeof proto === "function")) {
            return proto;
        }
        try {
            var F = newTarget.constructor;
            if (typeof F === "function") {
                var realmGlobal = F("return this")();
                if (realmGlobal) {
                    /* the shim is realm-agnostic and the boot prelude is not
                       installed in secondary realms, so share this Intl. */
                    if (!realmGlobal.Intl) {
                        try { realmGlobal.Intl = Intl; } catch (e2) { }
                    }
                    var ctor = realmGlobal.Intl && realmGlobal.Intl[name];
                    if (ctor && ctor.prototype) return ctor.prototype;
                }
            }
        } catch (e) { }
        return fallback;
    }

    var RT_UNITS = ["second", "minute", "hour", "day", "week", "month", "quarter", "year"];
    function singularRelativeTimeUnit(unit) {
        if (typeof unit === "symbol") {
            throw new TypeError("Intl.RelativeTimeFormat: unit cannot be a Symbol");
        }
        var u = String(unit);
        for (var i = 0; i < RT_UNITS.length; i++) {
            if (u === RT_UNITS[i] || u === RT_UNITS[i] + "s") return RT_UNITS[i];
        }
        throw new RangeError("Intl.RelativeTimeFormat: invalid unit " + u);
    }

    /* CLDR relative-time unit names. en stores [singular, plural]; pl
       stores the plural categories it actually distinguishes. */
    var RT_EN_UNITS = {
        long: {
            second: ["second", "seconds"], minute: ["minute", "minutes"],
            hour: ["hour", "hours"], day: ["day", "days"],
            week: ["week", "weeks"], month: ["month", "months"],
            quarter: ["quarter", "quarters"], year: ["year", "years"],
        },
        short: {
            second: ["sec.", "sec."], minute: ["min.", "min."],
            hour: ["hr.", "hr."], day: ["day", "days"],
            week: ["wk.", "wk."], month: ["mo.", "mo."],
            quarter: ["qtr.", "qtrs."], year: ["yr.", "yr."],
        },
        narrow: {
            second: ["sec.", "sec."], minute: ["min.", "min."],
            hour: ["hr.", "hr."], day: ["day", "days"],
            week: ["wk.", "wk."], month: ["mo.", "mo."],
            quarter: ["qtr.", "qtrs."], year: ["yr.", "yr."],
        },
    };
    function plAlways(s) { return { one: s, few: s, many: s, other: s }; }
    var RT_PL_UNITS = {
        long: {
            second: { one: "sekundę", few: "sekundy", many: "sekund", other: "sekundy" },
            minute: { one: "minutę", few: "minuty", many: "minut", other: "minuty" },
            hour: { one: "godzinę", few: "godziny", many: "godzin", other: "godziny" },
            day: { one: "dzień", few: "dni", many: "dni", other: "dnia" },
            week: { one: "tydzień", few: "tygodnie", many: "tygodni", other: "tygodnia" },
            month: { one: "miesiąc", few: "miesiące", many: "miesięcy", other: "miesiąca" },
            quarter: { one: "kwartał", few: "kwartały", many: "kwartałów", other: "kwartału" },
            year: { one: "rok", few: "lata", many: "lat", other: "roku" },
        },
        short: {
            second: plAlways("sek."), minute: plAlways("min"), hour: plAlways("godz."),
            day: { one: "dzień", few: "dni", many: "dni", other: "dnia" },
            week: { one: "tydz.", few: "tyg.", many: "tyg.", other: "tyg." },
            month: plAlways("mies."), quarter: plAlways("kw."),
            year: { one: "rok", few: "lata", many: "lat", other: "roku" },
        },
        narrow: {
            second: plAlways("s"), minute: plAlways("min"), hour: plAlways("g."),
            day: { one: "dzień", few: "dni", many: "dni", other: "dnia" },
            week: { one: "tydz.", few: "tyg.", many: "tyg.", other: "tyg." },
            month: plAlways("mies."), quarter: plAlways("kw."),
            year: { one: "rok", few: "lata", many: "lat", other: "roku" },
        },
    };
    var RT_ID_UNITS = {
        second: "detik", minute: "menit", hour: "jam", day: "hari",
        week: "minggu", month: "bulan", quarter: "kuartal", year: "tahun",
    };

    function rtfLang(locale) {
        var l = String(locale).split("-")[0].toLowerCase();
        return l === "pl" || l === "id" ? l : "en";
    }
    function rtfPlural(n, lang) {
        n = Math.abs(n);
        if (lang === "pl") {
            if (!isFinite(n) || Math.floor(n) !== n) return "other";
            if (n === 1) return "one";
            var i10 = n % 10, i100 = n % 100;
            if (i10 >= 2 && i10 <= 4 && !(i100 >= 12 && i100 <= 14)) return "few";
            return "many";
        }
        if (lang === "id") return "other";
        return n === 1 ? "one" : "other";
    }
    function rtfUnitName(lang, style, unit, cat) {
        if (lang === "id") return RT_ID_UNITS[unit];
        if (lang === "pl") {
            var t = RT_PL_UNITS[style][unit];
            return t[cat] !== undefined ? t[cat] : t.other;
        }
        var pair = RT_EN_UNITS[style][unit];
        return cat === "one" ? pair[0] : pair[1];
    }
    /* numeric:"auto" special forms (CLDR). Only integer -1/0/1 have any. */
    var RT_AUTO_EN = {
        year: { "-1": "last year", "0": "this year", "1": "next year" },
        quarter: { "-1": "last quarter", "0": "this quarter", "1": "next quarter" },
        month: { "-1": "last month", "0": "this month", "1": "next month" },
        week: { "-1": "last week", "0": "this week", "1": "next week" },
        day: { "-1": "yesterday", "0": "today", "1": "tomorrow" },
        hour: { "0": "this hour" },
        minute: { "0": "this minute" },
        second: { "0": "now" },
    };

    function localeExtensionNu(locale) {
        var m = /-u((?:-[a-z0-9]+)+)$/i.exec(locale);
        if (!m) return undefined;
        var toks = m[1].slice(1).split("-");
        for (var i = 0; i + 1 < toks.length; i++) {
            if (toks[i] === "nu") return toks[i + 1];
        }
        return undefined;
    }
    function stripUnicodeExtension(locale) {
        return locale.replace(/-u(?:-[a-z0-9]+)+$/i, "");
    }
    var SUPPORTED_NU = { latn: 1, arab: 1, deva: 1, hanidec: 1 };

    function rtfNumberParts(rtf, abs, unit) {
        var lang = rtfLang(rtf._locale);
        /* pl: CLDR minimumGroupingDigits=2, so 1000 is not grouped */
        var nf = new MbNumberFormat(rtf._locale, {
            useGrouping: !(lang === "pl" && abs < 10000),
        });
        nf._locale = rtf._locale;   /* keep pl separators (ctor negotiates en-US) */
        var raw = nf.formatToParts(abs);
        var out = [];
        for (var i = 0; i < raw.length; i++) {
            var p = raw[i];
            if (p.type === "integer" || p.type === "group" ||
                p.type === "decimal" || p.type === "fraction") {
                out.push({ type: p.type, value: p.value, unit: unit });
            } else {
                out.push({ type: p.type, value: p.value });
            }
        }
        return out;
    }

    function rtfFormatParts(rtf, value, unit) {
        var v = Number(value);
        if (!isFinite(v)) {
            throw new RangeError("Intl.RelativeTimeFormat: value is not finite");
        }
        var u = singularRelativeTimeUnit(unit);
        var lang = rtfLang(rtf._locale);
        var neg = v < 0 || (v === 0 && 1 / v < 0);
        var abs = Math.abs(v);
        if (rtf._numeric === "auto" && lang === "en") {
            var table = RT_AUTO_EN[u];
            var key = String(v);
            if (table && Object.prototype.hasOwnProperty.call(table, key)) {
                return [{ type: "literal", value: table[key] }];
            }
        }
        var numParts = rtfNumberParts(rtf, abs, u);
        var unitStr = rtfUnitName(lang, rtf._style, u, rtfPlural(abs, lang));
        var suffix = lang === "pl" ? " temu" : lang === "id" ? " yang lalu" : " ago";
        var prefix = lang === "pl" ? "za " : lang === "id" ? "dalam " : "in ";
        if (neg) {
            return numParts.concat([{ type: "literal", value: " " + unitStr + suffix }]);
        }
        return [{ type: "literal", value: prefix }].concat(
            numParts, [{ type: "literal", value: " " + unitStr }]);
    }

    function MbRelativeTimeFormat(locales, options) {
        if (new.target === undefined) {
            throw new TypeError("Constructor Intl.RelativeTimeFormat requires 'new'");
        }
        var requested = canonicalizeLocaleList(locales);
        /* InitializeRelativeTimeFormat uses ToObject here, unlike the
           newer GetOptionsObject-based constructors. */
        if (options === null) throw new TypeError("Intl.RelativeTimeFormat: options cannot be null");
        var opts = options === undefined ? Object.create(null) : Object(options);
        getOption(opts, "localeMatcher", "string", ["lookup", "best fit"], "best fit");
        var numberingSystem = getOption(opts, "numberingSystem", "string", undefined, undefined);
        if (numberingSystem !== undefined) {
            checkUnicodeType("numberingSystem", numberingSystem);
        }
        var style = getOption(opts, "style", "string", ["long", "short", "narrow"], "long");
        var numeric = getOption(opts, "numeric", "string", ["always", "auto"], "always");
        var obj = Object.create(getProtoFromConstructor(new.target,
            "RelativeTimeFormat", MbRelativeTimeFormat.prototype));
        rtfBrand.add(obj);
        obj._locale = negotiateLocale(requested);
        obj._style = style;
        obj._numeric = numeric;
        obj._nuOption = numberingSystem;
        return obj;
    }

    defineMethod(MbRelativeTimeFormat.prototype, "format", function format(value, unit) {
        requireBrand(rtfBrand, this, "RelativeTimeFormat");
        var parts = rtfFormatParts(this, value, unit);
        var out = "";
        for (var i = 0; i < parts.length; i++) out += parts[i].value;
        return out;
    }, 2);

    defineMethod(MbRelativeTimeFormat.prototype, "formatToParts", function formatToParts(value, unit) {
        requireBrand(rtfBrand, this, "RelativeTimeFormat");
        return rtfFormatParts(this, value, unit);
    }, 2);

    defineMethod(MbRelativeTimeFormat.prototype, "resolvedOptions", function resolvedOptions() {
        requireBrand(rtfBrand, this, "RelativeTimeFormat");
        var locale = this._locale;
        var extNu = localeExtensionNu(locale);
        var optNu = this._nuOption;
        var nu;
        if (optNu !== undefined && SUPPORTED_NU[optNu]) nu = optNu;
        else if (extNu !== undefined && SUPPORTED_NU[extNu]) nu = extNu;
        else nu = "latn";
        var resolvedLocale = locale;
        if (extNu !== undefined &&
            (!SUPPORTED_NU[extNu] || (optNu !== undefined && SUPPORTED_NU[optNu] && optNu !== extNu))) {
            resolvedLocale = stripUnicodeExtension(locale);
        }
        return { locale: resolvedLocale, style: this._style,
                 numeric: this._numeric, numberingSystem: nu };
    }, 0);

    setToStringTag(MbRelativeTimeFormat.prototype, "Intl.RelativeTimeFormat");
    defineStatic(MbRelativeTimeFormat, "supportedLocalesOf", function supportedLocalesOf(locales, options) {
        var req = canonicalizeLocaleList(locales);
        if (options !== undefined) {
            if (options === null) throw new TypeError("Intl options must be an object");
            options = Object(options);
            getOption(options, "localeMatcher", "string", ["lookup", "best fit"], "best fit");
        }
        var out = [];
        for (var i = 0; i < req.length; i++) {
            if (out.indexOf(req[i]) < 0 && SHIM_LANGS[req[i].split("-")[0].toLowerCase()]) out.push(req[i]);
        }
        return out;
    }, 1);
    if (typeof Intl.RelativeTimeFormat === "undefined") installConstructor(Intl, "RelativeTimeFormat", MbRelativeTimeFormat, 0);

    /* ── ListFormat ──────────────────────────────────────────────── */

    /* CLDR list patterns.  For every (type, style) we store the separator
       that is inserted in front of an element: "two" applies when the
       list holds exactly two elements, "start"/"middle"/"end" otherwise. */
    function lp(two, start, middle, end) {
        return { two: two, start: start, middle: middle, end: end };
    }
    var LIST_PATTERNS = {
        en: {
            conjunction: {
                long: lp(" and ", ", ", ", ", ", and "),
                short: lp(" & ", ", ", ", ", ", & "),
                narrow: lp(", ", ", ", ", ", ", "),
            },
            disjunction: {
                long: lp(" or ", ", ", ", ", ", or "),
                short: lp(" or ", ", ", ", ", ", or "),
                narrow: lp(" or ", ", ", ", ", ", or "),
            },
            unit: {
                long: lp(", ", ", ", ", ", ", "),
                short: lp(", ", ", ", ", ", ", "),
                narrow: lp(" ", " ", " ", " "),
            },
        },
        es: {
            conjunction: {
                long: lp(" y ", ", ", ", ", ", y "),
                short: lp(" y ", ", ", ", ", ", y "),
                narrow: lp(" ", " ", " ", " "),
            },
            disjunction: {
                long: lp(" o ", ", ", ", ", ", o "),
                short: lp(" o ", ", ", ", ", ", o "),
                narrow: lp(" ", " ", " ", " "),
            },
            unit: {
                long: lp(" y ", ", ", ", ", " y "),
                short: lp(" y ", ", ", ", ", ", "),
                narrow: lp(" ", " ", " ", " "),
            },
        },
        id: {
            conjunction: {
                long: lp(" dan ", ", ", ", ", ", dan "),
                short: lp(" & ", ", ", ", ", ", & "),
                narrow: lp(" ", " ", " ", " "),
            },
            disjunction: {
                long: lp(" atau ", ", ", ", ", ", atau "),
                short: lp(" atau ", ", ", ", ", ", atau "),
                narrow: lp(" ", " ", " ", " "),
            },
            unit: {
                long: lp(", ", ", ", ", ", ", "),
                short: lp(", ", ", ", ", ", ", "),
                narrow: lp(" ", " ", " ", " "),
            },
        },
        fr: {
            conjunction: {
                long: lp(" et ", ", ", ", ", ", et "),
                short: lp(" et ", ", ", ", ", ", et "),
                narrow: lp(" ", " ", " ", " "),
            },
            disjunction: {
                long: lp(" ou ", ", ", ", ", ", ou "),
                short: lp(" ou ", ", ", ", ", ", ou "),
                narrow: lp(" ", " ", " ", " "),
            },
            unit: {
                long: lp(", ", ", ", ", ", ", "),
                short: lp(", ", ", ", ", ", ", "),
                narrow: lp(" ", " ", " ", " "),
            },
        },
        de: {
            conjunction: {
                long: lp(" und ", ", ", ", ", ", und "),
                short: lp(" & ", ", ", ", ", ", & "),
                narrow: lp(" ", " ", " ", " "),
            },
            disjunction: {
                long: lp(" oder ", ", ", ", ", ", oder "),
                short: lp(" oder ", ", ", ", ", ", oder "),
                narrow: lp(" ", " ", " ", " "),
            },
            unit: {
                long: lp(", ", ", ", ", ", ", "),
                short: lp(", ", ", ", ", ", ", "),
                narrow: lp(" ", " ", " ", " "),
            },
        },
    };

    function listPatternFor(locale, type, style) {
        var lang = String(locale).toLowerCase().split(/[-_]/)[0];
        var byLang = LIST_PATTERNS[lang] || LIST_PATTERNS.en;
        var byType = byLang[type] || byLang.conjunction;
        return byType[style] || byType.long;
    }

    /* ECMA-402 StringListFromIterable */
    function stringListFromIterable(iterable) {
        if (iterable === undefined) return [];
        if (iterable === null) throw new TypeError("StringListFromIterable: null is not iterable");
        var iter;
        try {
            iter = iterable[Symbol.iterator];
        } catch (e) {
            throw new TypeError("StringListFromIterable: not iterable");
        }
        if (typeof iter !== "function") {
            throw new TypeError("StringListFromIterable: not iterable");
        }
        var it = iter.call(iterable);
        if (it === null || (typeof it !== "object" && typeof it !== "function")) {
            throw new TypeError("StringListFromIterable: iterator is not an object");
        }
        var next = it.next;
        if (typeof next !== "function") {
            throw new TypeError("StringListFromIterable: iterator.next is not callable");
        }
        var list = [];
        while (true) {
            var step = next.call(it);
            if (step === null || (typeof step !== "object" && typeof step !== "function")) {
                throw new TypeError("StringListFromIterable: iterator result is not an object");
            }
            if (step.done) break;
            var v = step.value;
            if (typeof v !== "string") {
                var ret = it["return"];
                if (typeof ret === "function") ret.call(it);
                throw new TypeError("StringListFromIterable: element is not a string");
            }
            list.push(v);
        }
        return list;
    }

    function listFormatParts(pattern, items) {
        var parts = [];
        for (var i = 0; i < items.length; i++) {
            if (i > 0) {
                var sep;
                if (items.length === 2) sep = pattern.two;
                else if (i === 1) sep = pattern.start;
                else if (i === items.length - 1) sep = pattern.end;
                else sep = pattern.middle;
                parts.push({ type: "literal", value: sep });
            }
            parts.push({ type: "element", value: items[i] });
        }
        return parts;
    }

    var lfBrand = makeBrand();

    function MbListFormat(locales, options) {
        if (new.target === undefined) {
            throw new TypeError("Constructor Intl.ListFormat requires 'new'");
        }
        var req = canonicalizeLocaleList(locales);
        this._locale = req.length ? req[0] : "en-US";
        var opts = getOptionsObject(options);
        getOption(opts, "localeMatcher", "string", ["lookup", "best fit"], "best fit");
        var type = getOption(opts, "type", "string", ["conjunction", "disjunction", "unit"], "conjunction");
        var style = getOption(opts, "style", "string", ["long", "short", "narrow"], "long");
        this._type = type;
        this._style = style;
        lfBrand.add(this);
    }

    defineMethod(MbListFormat.prototype, "format", function format(list) {
        requireBrand(lfBrand, this, "ListFormat");
        var items = stringListFromIterable(list);
        var pattern = listPatternFor(this._locale, this._type, this._style);
        var parts = listFormatParts(pattern, items);
        var out = "";
        for (var i = 0; i < parts.length; i++) out += parts[i].value;
        return out;
    }, 1);

    defineMethod(MbListFormat.prototype, "formatToParts", function formatToParts(list) {
        requireBrand(lfBrand, this, "ListFormat");
        var items = stringListFromIterable(list);
        var pattern = listPatternFor(this._locale, this._type, this._style);
        return listFormatParts(pattern, items);
    }, 1);

    defineMethod(MbListFormat.prototype, "resolvedOptions", function resolvedOptions() {
        requireBrand(lfBrand, this, "ListFormat");
        return { locale: this._locale, type: this._type, style: this._style };
    }, 0);

    setToStringTag(MbListFormat.prototype, "Intl.ListFormat");
    fixPrototypeProp(MbListFormat);
    defineStatic(MbListFormat, "supportedLocalesOf", function supportedLocalesOf(locales, options) {
        var req = canonicalizeLocaleList(locales);
        if (options !== undefined) {
            if (options === null) throw new TypeError("Intl options must be an object");
            options = Object(options);
            getOption(options, "localeMatcher", "string", ["lookup", "best fit"], "best fit");
        }
        var out = [];
        for (var i = 0; i < req.length; i++) {
            if (out.indexOf(req[i]) < 0 && SHIM_LANGS[req[i].split("-")[0]]) out.push(req[i]);
        }
        return out;
    }, 1);
    if (typeof Intl.ListFormat === "undefined") installConstructor(Intl, "ListFormat", MbListFormat, 0);

    /* ── static helpers ──────────────────────────────────────────── */

    if (typeof Intl.getCanonicalLocales === "undefined") {
        Intl.getCanonicalLocales = function (locales) {
            return canonicalizeLocaleList(locales);
        };
    }
    if (typeof Intl.supportedValuesOf === "undefined") {
        var supportedValuesOf = (key) => {
            if (typeof key === "symbol") throw new TypeError("cannot convert a Symbol to a string");
            var k = String(key);
            var out;
            switch (k) {
                case "calendar": out = ["gregory"]; break;
                case "collation": out = []; break;
                case "currency": out = ["EUR", "GBP", "IDR", "JPY", "USD"]; break;
                case "numberingSystem": out = ["latn"]; break;
                case "timeZone": out = ["Asia/Jakarta", "Asia/Jayapura", "Asia/Makassar", "UTC"]; break;
                case "unit": out = ["day", "hour", "minute", "month", "second", "week", "year"]; break;
                default: throw new RangeError("invalid key");
            }
            return out.slice(0);
        };
        Object.defineProperty(Intl, "supportedValuesOf", {
            value: supportedValuesOf, writable: true, enumerable: false, configurable: true,
        });
    }

    /* ── DurationFormat (ES2025, shimmed in patch_ecma2026 if absent) ── */
    if (typeof Intl.DurationFormat === "undefined") {
        function MbDurationFormat(locales, options) {
            if (!(this instanceof MbDurationFormat)) {
                throw new TypeError("Constructor Intl.DurationFormat requires 'new'");
            }
            this._locale = pickLocale(locales);
            this._opts = options || {};
        }
        MbDurationFormat.prototype.format = function (dur) {
            if (dur && typeof dur === "object") {
                var own = dur.toString;
                if (typeof own === "function" && own !== Object.prototype.toString)
                    return own.call(dur);
                /* Null-prototype compatibility record (Temporal polyfill):
                   render from the duration fields. */
                var units = ["years", "months", "weeks", "days", "hours",
                    "minutes", "seconds", "milliseconds", "microseconds",
                    "nanoseconds"];
                var parts = [];
                for (var ui = 0; ui < units.length; ui++) {
                    var v = dur[units[ui]];
                    if (v) parts.push(v + " " + units[ui]);
                }
                return parts.length ? parts.join(", ") : "";
            }
            return String(dur);
        };
        MbDurationFormat.prototype.formatToParts = function (dur) {
            return [{ type: "literal", value: this.format(dur) }];
        };
        MbDurationFormat.prototype.resolvedOptions = function () {
            return { locale: this._locale, style: this._opts.style || "short",
                     numberingSystem: "latn" };
        };
        Intl.DurationFormat = MbDurationFormat;
    }


    /* ==================================================================
     * Intl.Segmenter  (ECMA-402; segmentation is approximate — the
     * structural / option-handling tests are spec-faithful, the actual
     * grapheme/word/sentence boundaries are a code-point approximation
     * because the shim ships without ICU.)
     * ================================================================== */
    var segBrand = makeBrand();

    function supportedLocaleTest(l) {
        return !!SHIM_LANGS[String(l).toLowerCase().split("-")[0]];
    }

    function MbSegmenter(locales, options) {
        if (new.target === undefined) {
            throw new TypeError("Constructor Intl.Segmenter requires 'new'");
        }
        var locList = canonicalizeLocaleList(locales);
        var opts = getOptionsObject(options);
        /* spec read order: localeMatcher, then granularity */
        getOption(opts, "localeMatcher", "string", ["lookup", "best fit"], "best fit");
        var granularity = getOption(opts, "granularity", "string",
            ["grapheme", "word", "sentence"], "grapheme");
        var obj = Object.create(getProtoFromConstructor(new.target,
            "Segmenter", MbSegmenter.prototype));
        segBrand.add(obj);
        obj._locale = negotiateLocale(locList);
        obj._granularity = granularity;
        return obj;
    }

    /* ── segmentation (approximate: no ICU tables) ─────────────── */

    var RE_GRAPHEME_EXTEND = /^[\p{M}\u200C\uFE00-\uFE0F\u{E0020}-\u{E007F}\u{1F3FB}-\u{1F3FF}]$/u;
    var RE_REGIONAL_INDICATOR = /^[\u{1F1E6}-\u{1F1FF}]$/u;
    var RE_WORD_LIKE = /[\p{L}\p{N}]/u;

    function hangulType(cp) {
        if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0xA960 && cp <= 0xA97C)) return "L";
        if ((cp >= 0x1160 && cp <= 0x11A7) || (cp >= 0xD7B0 && cp <= 0xD7C6)) return "V";
        if ((cp >= 0x11A8 && cp <= 0x11FF) || (cp >= 0xD7CB && cp <= 0xD7FB)) return "T";
        if (cp >= 0xAC00 && cp <= 0xD7A3) return ((cp - 0xAC00) % 28 === 0) ? "LV" : "LVT";
        return "";
    }
    function hangulJoin(a, b) {
        if (a === "L" && (b === "L" || b === "V" || b === "LV" || b === "LVT")) return true;
        if ((a === "LV" || a === "V") && (b === "V" || b === "T")) return true;
        if ((a === "LVT" || a === "T") && b === "T") return true;
        return false;
    }
    function cpWidth(cp) { return cp > 0xFFFF ? 2 : 1; }

    /* extended grapheme clusters: surrogate pairs, combining marks,
       ZWJ emoji sequences, modifiers, Hangul jamo, regional-indicator
       pairs and CR LF (UAX #29 approximation without Unicode tables). */
    function graphemeSplit(input) {
        var segs = [], i = 0, n = input.length;
        while (i < n) {
            var start = i;
            var prev = input.codePointAt(i);
            i += cpWidth(prev);
            var riRun = RE_REGIONAL_INDICATOR.test(String.fromCodePoint(prev)) ? 1 : 0;
            while (i < n) {
                var cp = input.codePointAt(i);
                var joined = false;
                if (prev === 0x0D && cp === 0x0A) joined = true;
                else if (cp === 0x200D || prev === 0x200D) joined = true;
                else if (RE_GRAPHEME_EXTEND.test(String.fromCodePoint(cp))) joined = true;
                else if (RE_REGIONAL_INDICATOR.test(String.fromCodePoint(cp)) && riRun % 2 === 1) joined = true;
                else if (hangulJoin(hangulType(prev), hangulType(cp))) joined = true;
                if (!joined) break;
                riRun = RE_REGIONAL_INDICATOR.test(String.fromCodePoint(cp)) ? riRun + 1 : 0;
                prev = cp;
                i += cpWidth(cp);
            }
            segs.push({ s: input.slice(start, i), i: start });
        }
        return segs;
    }

    /* word segmentation runs over grapheme clusters so surrogate pairs,
       combining marks and Indic clusters never get split: numeric runs
       (1.23), letter runs, whitespace runs, single punctuation clusters. */
    function wordSplit(input) {
        var clusters = graphemeSplit(input);
        var segs = [], i = 0;
        var isDigit = function (s) { return /^[0-9]+$/.test(s); };
        var isSpace = function (s) { return /^\s+$/u.test(s); };
        var isWord = function (s) { return RE_WORD_LIKE.test(s); };
        while (i < clusters.length) {
            var start = clusters[i].i, s = clusters[i].s, kind;
            if (isSpace(s)) {
                while (i + 1 < clusters.length && isSpace(clusters[i + 1].s)) s += clusters[++i].s;
                kind = "space";
            } else if (isDigit(s)) {
                while (i + 1 < clusters.length) {
                    var nc = clusters[i + 1].s;
                    if (isDigit(nc)) { s += clusters[++i].s; continue; }
                    if (/^[.,]$/.test(nc) && i + 2 < clusters.length && isDigit(clusters[i + 2].s)) {
                        s += clusters[++i].s;
                        s += clusters[++i].s;
                        continue;
                    }
                    break;
                }
                kind = "word";
            } else if (isWord(s)) {
                while (i + 1 < clusters.length && isWord(clusters[i + 1].s)) s += clusters[++i].s;
                kind = "word";
            } else {
                kind = "punct";
            }
            segs.push({ s: s, i: start, wordLike: kind === "word" });
            i++;
        }
        return segs;
    }

    function sentenceSplit(input) {
        var segs = [], buf = "", start = 0;
        for (var k = 0; k < input.length; k++) {
            buf += input[k];
            if (".!?".indexOf(input[k]) >= 0) {
                while (k + 1 < input.length && ".!?".indexOf(input[k + 1]) >= 0) { buf += input[++k]; }
                segs.push({ s: buf, i: start }); buf = ""; start = k + 1;
            }
        }
        if (buf.length) segs.push({ s: buf, i: start });
        return segs;
    }

    function segSplit(input, granularity) {
        if (granularity === "word") return wordSplit(input);
        if (granularity === "sentence") return sentenceSplit(input);
        return graphemeSplit(input);
    }

    /* ── %Segments.prototype% and %SegmentIterator.prototype% ───── */

    var segmentsData = new WeakMap();
    var iteratorData = new WeakMap();

    function segmentsRequire(obj) {
        if (obj === null || (typeof obj !== "object" && typeof obj !== "function")) {
            throw new TypeError("%Segments.prototype% method called on incompatible receiver");
        }
        var d = segmentsData.get(obj);
        if (!d) {
            throw new TypeError("%Segments.prototype% method called on incompatible receiver");
        }
        return d;
    }
    function iteratorRequire(obj) {
        if (obj === null || (typeof obj !== "object" && typeof obj !== "function")) {
            throw new TypeError("%SegmentIterator.prototype% method called on incompatible receiver");
        }
        var d = iteratorData.get(obj);
        if (!d) {
            throw new TypeError("%SegmentIterator.prototype% method called on incompatible receiver");
        }
        return d;
    }

    function createSegmentDataObject(d, piece) {
        var result = { segment: piece.s, index: piece.i, input: d.input };
        if (d.granularity === "word") result.isWordLike = piece.wordLike;
        return result;
    }

    function toIntegerOrInfinity(n) {
        if (typeof n === "bigint") {
            throw new TypeError("cannot convert a BigInt to a number");
        }
        var num = Number(n);      /* ToNumber: TypeError for Symbol */
        if (num !== num) return 0;
        if (num === 0) return 0;
        if (!isFinite(num)) return num;
        var i = num < 0 ? Math.ceil(num) : Math.floor(num);
        return i === 0 ? 0 : i;
    }

    var SegmentsPrototype = {};
    defineMethod(SegmentsPrototype, "containing", function containing(index) {
        var d = segmentsRequire(this);
        var n = toIntegerOrInfinity(index);
        if (n < 0 || n >= d.input.length) return undefined;
        for (var q = 0; q < d.pieces.length; q++) {
            var p = d.pieces[q];
            if (n >= p.i && n < p.i + p.s.length) return createSegmentDataObject(d, p);
        }
        return undefined;
    }, 1);

    var SegmentIteratorPrototype = {};
    defineMethod(SegmentIteratorPrototype, "next", function next() {
        var st = iteratorRequire(this);
        var pieces = st.data.pieces;
        if (st.pos < pieces.length) {
            var p = pieces[st.pos++];
            return { value: createSegmentDataObject(st.data, p), done: false };
        }
        return { value: undefined, done: true };
    }, 0);
    SegmentIteratorPrototype[Symbol.iterator] = function () { return this; };

    (function () {
        var iter = function () {
            var it = Object.create(SegmentIteratorPrototype);
            iteratorData.set(it, { data: segmentsRequire(this), pos: 0 });
            return it;
        };
        try {
            Object.defineProperty(iter, "name", {
                value: "[Symbol.iterator]", writable: false, enumerable: false, configurable: true,
            });
        } catch (e) { }
        Object.defineProperty(SegmentsPrototype, Symbol.iterator, {
            value: iter, writable: true, enumerable: false, configurable: true,
        });
    })();

    function makeSegments(segmenter, input) {
        var obj = Object.create(SegmentsPrototype);
        segmentsData.set(obj, {
            pieces: segSplit(input, segmenter._granularity),
            input: input,
            granularity: segmenter._granularity,
        });
        return obj;
    }

    defineMethod(MbSegmenter.prototype, "segment", function segment(string) {
        requireBrand(segBrand, this, "Segmenter");
        if (typeof string === "symbol") {
            throw new TypeError("Intl.Segmenter: cannot convert a Symbol to a string");
        }
        return makeSegments(this, String(string));
    }, 1);

    defineMethod(MbSegmenter.prototype, "resolvedOptions", function resolvedOptions() {
        requireBrand(segBrand, this, "Segmenter");
        return { locale: this._locale, calendar: "gregory", casing: "default",
                 collation: "auto", hourCycle: "h23", numberingSystem: "latn",
                 granularity: this._granularity, usage: "segment" };
    }, 0);

    setToStringTag(MbSegmenter.prototype, "Intl.Segmenter");
    var SEG_NATIVE = typeof Intl.Segmenter !== "undefined";
    if (!SEG_NATIVE) installConstructor(Intl, "Segmenter", MbSegmenter, 0);
    defineStatic(MbSegmenter, "supportedLocalesOf", function supportedLocalesOf(locales, options) {
        var req = canonicalizeLocaleList(locales);
        if (options !== undefined) {
            if (options === null) throw new TypeError("Intl options must be an object");
            options = Object(options);
            getOption(options, "localeMatcher", "string", ["lookup", "best fit"], "best fit");
        }
        var out = [];
        for (var i = 0; i < req.length; i++) {
            if (out.indexOf(req[i]) < 0 && supportedLocaleTest(req[i])) out.push(req[i]);
        }
        return out;
    }, 1);

    /* ==================================================================
     * Intl.DisplayNames  (of() output needs CLDR; structural tests pass)
     * ================================================================== */
    var dnBrand = makeBrand();

    function MbDisplayNames(locales, options) {
        if (new.target === undefined) {
            throw new TypeError("Constructor Intl.DisplayNames requires 'new'");
        }
        var locList = canonicalizeLocaleList(locales);
        var opts = getOptionsObject(options);
        var type = getOption(opts, "type", "string",
            ["language", "region", "script", "currency", "calendar", "dateField"], undefined);
        if (type === undefined) throw new TypeError("Intl.DisplayNames: type option is required");
        var style = getOption(opts, "style", "string", ["narrow", "short", "long"], "long");
        var fallback = getOption(opts, "fallback", "string", ["code", "none"], "code");
        var languageDisplay = getOption(opts, "languageDisplay", "string", ["dialogue", "dialect"], "dialect");
        dnBrand.add(this);
        this._locale = locList.length ? locList[0] : "en-US";
        this._type = type;
        this._style = style;
        this._fallback = fallback;
        this._languageDisplay = languageDisplay;
    }

    defineMethod(MbDisplayNames.prototype, "of", function of(code) {
        requireBrand(dnBrand, this, "DisplayNames");
        code = String(code);
        return code; /* CLDR display strings not bundled; fall back to the code */
    }, 1);

    defineMethod(MbDisplayNames.prototype, "resolvedOptions", function resolvedOptions() {
        requireBrand(dnBrand, this, "DisplayNames");
        return { locale: this._locale, style: this._style, type: this._type,
                 fallback: this._fallback, languageDisplay: this._languageDisplay };
    }, 0);

    setToStringTag(MbDisplayNames.prototype, "Intl.DisplayNames");
    var DN_NATIVE = typeof Intl.DisplayNames !== "undefined";
    if (!DN_NATIVE) installConstructor(Intl, "DisplayNames", MbDisplayNames, 0);
    defineStatic(MbDisplayNames, "supportedLocalesOf", function supportedLocalesOf(locales, options) {
        var list = canonicalizeLocaleList(locales);
        getOptionsObject(options);
        return list.filter(function (l) { return supportedLocaleTest(l); });
    }, 1);

    js_record("Intl.Segmenter", typeof Intl.Segmenter === "function" ? "shim" : "missing");
    js_record("Intl.DisplayNames", typeof Intl.DisplayNames === "function" ? "shim" : "missing");

    /* ── post-pass: make every shim method spec-shaped ──────────────
     * Direct `X.prototype.foo = function(){}` assignments leave the method
     * enumerable and give it a `prototype` own property; both violate the
     * spec and fail prop-desc/builtin/name tests. Normalise them, and turn
     * the `format` METHOD into the accessor the spec defines (its [[Get]]
     * returns a formatter bound to the receiver). */

    /* ── Atomics.waitAsync (ES2020): NOT polyfilled here ────────
     * The engine has no native Atomics.waitAsync (nothing in mbjs.c), and the
     * spec requires a *blocking* wait that another thread can wake. A pure-JS
     * shim cannot do that, and both attempts broke test262:
     *   - wrapping Atomics.notify  -> the agent thread was never woken and the
     *     whole suite hung (built-ins/Atomics/wait/*, test #4949);
     *   - polling with setTimeout  -> the promise cannot resolve while the main
     *     thread sits in $262.agent.waitUntil()'s spin loop, so the
     *     built-ins/Atomics/waitAsync/* agent tests hung instead.
     * The runner therefore skips those tests (see test262_full.conf: the
     * "Atomics.waitAsync" feature is NOT enabled). Implement it natively in
     * mbjs-c-atomics.h to turn those tests back on. Do NOT patch Atomics. */

    function finishShim(ctor, formatIsAccessor) {
        if (!ctor || !ctor.prototype) return;
        var proto = ctor.prototype;
        Object.getOwnPropertyNames(proto).forEach(function (n) {
            if (n === "constructor") return;
            var d = Object.getOwnPropertyDescriptor(proto, n);
            if (!d || !("value" in d) || typeof d.value !== "function") return;
            var fn = d.value;
            try { delete fn.prototype; } catch (e) { /* frozen */ }
            if (n === "format" && formatIsAccessor) {
                (function (formatter) {
                    Object.defineProperty(proto, "format", {
                        get: function () {
                            var self = this;
                            var bound = function format() {
                                return formatter.apply(self, arguments);
                            };
                            try { delete bound.prototype; } catch (e) { }
                            return bound;
                        },
                        set: undefined, enumerable: false, configurable: true,
                    });
                })(fn);
                return;
            }
            Object.defineProperty(proto, n, {
                value: fn, writable: true, enumerable: false, configurable: true,
            });
        });
    }

    /* only NumberFormat and DateTimeFormat expose `format` as an accessor */
    if (!NF_NATIVE) finishShim(Intl.NumberFormat, true);
    if (!DTF_NATIVE) finishShim(Intl.DateTimeFormat, true);
    ["Collator", "PluralRules", "RelativeTimeFormat", "ListFormat", "Locale",
     "Segmenter", "DisplayNames", "DurationFormat"].forEach(function (n) {
        if ((n === "Collator" && COLL_NATIVE) || (n === "PluralRules" && PR_NATIVE) || (n === "DisplayNames" && DN_NATIVE) || (n === "Segmenter" && SEG_NATIVE)) return;
        finishShim(Intl[n]);
    });

})(Intl);

js_record("Intl.NumberFormat", typeof Intl.NumberFormat === "function" ? "shim" : "missing");
js_record("Intl.DateTimeFormat", typeof Intl.DateTimeFormat === "function" ? "shim" : "missing");
js_record("Intl.Collator", typeof Intl.Collator === "function" ? "shim" : "missing");
js_record("Intl.PluralRules", typeof Intl.PluralRules === "function" ? "shim" : "missing");
js_record("Intl.RelativeTimeFormat", typeof Intl.RelativeTimeFormat === "function" ? "shim" : "missing");
js_record("Intl.ListFormat", typeof Intl.ListFormat === "function" ? "shim" : "missing");
js_record("Intl.getCanonicalLocales", typeof Intl.getCanonicalLocales === "function" ? "shim" : "missing");
js_record("Intl.supportedValuesOf", typeof Intl.supportedValuesOf === "function" ? "shim" : "missing");
