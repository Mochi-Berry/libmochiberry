/* builtin-async-iterator.js — AsyncIterator global + ES2027 async iterator
 * helpers. Compiled to builtin-async-iterator.h and installed once per
 * context at the end of MBJS_AddIntrinsicPromise().
 *
 * Receives intrinsics via arguments because it runs during realm setup
 * before the global object is complete. */
;(function(AsyncIteratorPrototype, PromiseCtor, TypeErrorCtor, ObjectCtor,
           globalObj, asyncIteratorSymbol, iteratorSymbol,
           toStringTagSymbol) {
    "use strict";

    function isObject(v) {
        return (typeof v === "object" && v !== null) ||
               typeof v === "function";
    }
    function assertObject(v, msg) {
        if (!isObject(v)) throw new TypeErrorCtor(msg);
    }
    function assertCallable(fn, msg) {
        if (typeof fn !== "function") throw new TypeErrorCtor(msg);
    }
    function promiseResolved(v) {
        return PromiseCtor.resolve(v);
    }
    function promiseRejected(e) {
        return PromiseCtor.reject(e);
    }
    function toLimit(v) {
        if (typeof v === "symbol")
            throw new TypeErrorCtor("cannot convert a Symbol to a number");
        var n = Number(v);
        if (n !== n) return 0; // NaN -> 0
        if (n === Infinity || n === -Infinity) return n;
        return Math.trunc(n);
    }

    /* Wrap an async iterator so it is also an async iterable. */
    function asyncIterableOf(iter) {
        var o = {};
        ObjectCtor.defineProperty(o, asyncIteratorSymbol, {
            value: function() { return iter; },
            writable: true, enumerable: false, configurable: true
        });
        return o;
    }

    /* AsyncFromSyncIterator semantics: sync iterator -> async iterator that
       awaits each yielded value and wraps abrupt completions as rejections. */
    function wrapSyncIterator(syncIter) {
        assertObject(syncIter, "iterator is not an object");
        function step(name, args) {
            return new PromiseCtor(function(resolve, reject) {
                var method;
                try {
                    method = syncIter[name];
                } catch (e) { reject(e); return; }
                if (method === undefined || method === null) {
                    if (name === "return") {
                        resolve({ value: args[0], done: true });
                        return;
                    }
                    reject(new TypeErrorCtor(name + " is not a function"));
                    return;
                }
                if (typeof method !== "function") {
                    reject(new TypeErrorCtor(name + " is not a function"));
                    return;
                }
                var res;
                try {
                    res = method.apply(syncIter, args);
                    assertObject(res, "iterator result is not an object");
                } catch (e) { reject(e); return; }
                PromiseCtor.resolve(res.value).then(function(value) {
                    resolve({ value: value, done: !!res.done });
                }, reject);
            });
        }
        var wrapper = ObjectCtor.create(AsyncIteratorPrototype);
        ObjectCtor.defineProperty(wrapper, "next", {
            value: function() { return step("next", arguments); },
            writable: true, enumerable: false, configurable: true
        });
        ObjectCtor.defineProperty(wrapper, "return", {
            value: function() { return step("return", arguments); },
            writable: true, enumerable: false, configurable: true
        });
        ObjectCtor.defineProperty(wrapper, "throw", {
            value: function() { return step("throw", arguments); },
            writable: true, enumerable: false, configurable: true
        });
        ObjectCtor.defineProperty(wrapper, asyncIteratorSymbol, {
            value: function() { return this; },
            writable: true, enumerable: false, configurable: true
        });
        return wrapper;
    }

    /* GetAsyncIterator: prefer Symbol.asyncIterator, else wrap the sync
       iterator protocol. Throws synchronously on invalid inputs. */
    function getAsyncIterator(obj) {
        assertObject(obj, "value is not an object");
        var method = obj[asyncIteratorSymbol];
        var sync = false;
        if (method === undefined || method === null) {
            method = obj[iteratorSymbol];
            if (method === undefined || method === null)
                throw new TypeErrorCtor("object is not async iterable");
            sync = true;
        }
        if (typeof method !== "function")
            throw new TypeErrorCtor("iterator method is not callable");
        var iter = method.call(obj);
        if (sync) return wrapSyncIterator(iter);
        assertObject(iter, "iterator is not an object");
        return iter;
    }

    function callNext(iter) {
        var p;
        try {
            p = PromiseCtor.resolve(iter.next());
        } catch (e) { return promiseRejected(e); }
        return p.then(function(res) {
            assertObject(res, "iterator result is not an object");
            return res;
        });
    }

    function closeSource(iter, value) {
        var method;
        try { method = iter.return; }
        catch (e) { return promiseRejected(e); }
        if (method === undefined || method === null)
            return promiseResolved({ value: value, done: true });
        if (typeof method !== "function")
            return promiseRejected(new TypeErrorCtor("return is not a function"));
        var p;
        try { p = PromiseCtor.resolve(method.call(iter, value)); }
        catch (e) { return promiseRejected(e); }
        return p.then(function(res) {
            assertObject(res, "iterator result is not an object");
            return res;
        });
    }

    /* %AsyncIteratorHelperPrototype%: helper objects created by map/filter/
       take/drop/flatMap. Each wraps a private async generator that handles
       source closing via for-await semantics. */
    var helperProto = ObjectCtor.create(AsyncIteratorPrototype);
    var helperGenerators = new WeakMap();
    ObjectCtor.defineProperty(helperProto, toStringTagSymbol, {
        value: "AsyncIterator Helper",
        writable: false, enumerable: false, configurable: true
    });
    ObjectCtor.defineProperty(helperProto, asyncIteratorSymbol, {
        value: function() { return this; },
        writable: true, enumerable: false, configurable: true
    });
    ObjectCtor.defineProperty(helperProto, "next", {
        value: function next() {
            var g = helperGenerators.get(this);
            if (!g) return promiseRejected(new TypeErrorCtor("incompatible receiver"));
            return g.next();
        },
        writable: true, enumerable: false, configurable: true
    });
    ObjectCtor.defineProperty(helperProto, "return", {
        value: function ret(value) {
            var g = helperGenerators.get(this);
            if (!g) return promiseRejected(new TypeErrorCtor("incompatible receiver"));
            return g.return(value);
        },
        writable: true, enumerable: false, configurable: true
    });

    function makeHelper(generator) {
        var helper = ObjectCtor.create(helperProto);
        helperGenerators.set(helper, generator);
        return helper;
    }

    /* Lazy helpers via async generators: for-await automatically performs
       AsyncIteratorClose on break/return/throw paths. */
    function makeMap(src, mapper, thisArg) {
        var g = (async function*() {
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                yield mapper.call(thisArg, v, i++);
            }
        })();
        return makeHelper(g);
    }
    function makeFilter(src, pred, thisArg) {
        var g = (async function*() {
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                if (await pred.call(thisArg, v, i++)) yield v;
            }
        })();
        return makeHelper(g);
    }
    function makeTake(src, limit) {
        var g = (async function*() {
            if (!(limit > 0)) {
                await closeSource(src, undefined);
                return;
            }
            var remaining = limit;
            for await (var v of asyncIterableOf(src)) {
                yield v;
                if (remaining !== Infinity) {
                    remaining -= 1;
                    if (remaining <= 0) break;
                }
            }
        })();
        return makeHelper(g);
    }
    function makeDrop(src, limit) {
        var g = (async function*() {
            var skip = limit > 0 ? limit : 0;
            for await (var v of asyncIterableOf(src)) {
                if (skip > 0) { skip -= 1; continue; }
                yield v;
            }
        })();
        return makeHelper(g);
    }
    function makeFlatMap(src, mapper, thisArg) {
        var g = (async function*() {
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                var mapped = await mapper.call(thisArg, v, i++);
                var inner = getAsyncIterator(mapped);
                for await (var w of asyncIterableOf(inner)) yield w;
            }
        })();
        return makeHelper(g);
    }

    function defineMethod(name, fn) {
        if (ObjectCtor.prototype.hasOwnProperty.call(AsyncIteratorPrototype, name))
            return;
        ObjectCtor.defineProperty(AsyncIteratorPrototype, name, {
            value: fn, writable: true, enumerable: false, configurable: true
        });
    }

    defineMethod("map", function map(mapper, thisArg) {
        assertCallable(mapper, "mapper is not a function");
        return makeMap(getAsyncIterator(this), mapper, thisArg);
    });
    defineMethod("filter", function filter(predicate, thisArg) {
        assertCallable(predicate, "predicate is not a function");
        return makeFilter(getAsyncIterator(this), predicate, thisArg);
    });
    defineMethod("take", function take(limit) {
        var n = toLimit(limit);
        return makeTake(getAsyncIterator(this), n);
    });
    defineMethod("drop", function drop(limit) {
        var n = toLimit(limit);
        return makeDrop(getAsyncIterator(this), n);
    });
    defineMethod("flatMap", function flatMap(mapper, thisArg) {
        assertCallable(mapper, "mapper is not a function");
        return makeFlatMap(getAsyncIterator(this), mapper, thisArg);
    });
    defineMethod("toArray", function toArray() {
        var src = getAsyncIterator(this);
        return (async function() {
            var out = [];
            for await (var v of asyncIterableOf(src)) out.push(v);
            return out;
        })();
    });
    defineMethod("forEach", function forEach(fn, thisArg) {
        assertCallable(fn, "callback is not a function");
        var src = getAsyncIterator(this);
        return (async function() {
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                await fn.call(thisArg, v, i++);
            }
            return undefined;
        })();
    });
    defineMethod("reduce", function reduce(reducer) {
        assertCallable(reducer, "reducer is not a function");
        var hasInitial = arguments.length > 1;
        var initial = arguments[1];
        var src = getAsyncIterator(this);
        return (async function() {
            var acc = initial;
            var hasAcc = hasInitial;
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                if (!hasAcc) {
                    acc = v;
                    hasAcc = true;
                } else {
                    acc = await reducer(acc, v, i);
                }
                i++;
            }
            if (!hasAcc)
                throw new TypeErrorCtor(
                    "Reduce of empty async iterator with no initial value");
            return acc;
        })();
    });
    defineMethod("some", function some(predicate, thisArg) {
        assertCallable(predicate, "predicate is not a function");
        var src = getAsyncIterator(this);
        return (async function() {
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                if (await predicate.call(thisArg, v, i++)) return true;
            }
            return false;
        })();
    });
    defineMethod("every", function every(predicate, thisArg) {
        assertCallable(predicate, "predicate is not a function");
        var src = getAsyncIterator(this);
        return (async function() {
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                if (!(await predicate.call(thisArg, v, i++))) return false;
            }
            return true;
        })();
    });
    defineMethod("find", function find(predicate, thisArg) {
        assertCallable(predicate, "predicate is not a function");
        var src = getAsyncIterator(this);
        return (async function() {
            var i = 0;
            for await (var v of asyncIterableOf(src)) {
                if (await predicate.call(thisArg, v, i++)) return v;
            }
            return undefined;
        })();
    });

    /* Global AsyncIterator abstract constructor. */
    function AsyncIterator() {
        throw new TypeErrorCtor(
            "AsyncIterator is an abstract class and cannot be constructed directly");
    }
    ObjectCtor.defineProperty(AsyncIterator, "name", {
        value: "AsyncIterator", configurable: true
    });
    ObjectCtor.defineProperty(AsyncIterator, "length", {
        value: 0, configurable: true
    });
    ObjectCtor.defineProperty(AsyncIterator, "prototype", {
        value: AsyncIteratorPrototype,
        writable: false, enumerable: false, configurable: false
    });
    if (!ObjectCtor.prototype.hasOwnProperty.call(
            AsyncIteratorPrototype, "constructor")) {
        ObjectCtor.defineProperty(AsyncIteratorPrototype, "constructor", {
            value: AsyncIterator, writable: true,
            enumerable: false, configurable: true
        });
    }

    function isAsyncIteratorObject(x) {
        if (!isObject(x)) return false;
        if (ObjectCtor.prototype.isPrototypeOf.call(AsyncIteratorPrototype, x) === false)
            return false;
        if (typeof x.next !== "function") return false;
        var m = x[asyncIteratorSymbol];
        if (typeof m !== "function") return false;
        return m.call(x) === x;
    }

    ObjectCtor.defineProperty(AsyncIterator, "from", {
        value: function from(O) {
            assertObject(O, "value is not an object");
            var method = O[asyncIteratorSymbol];
            var sync = false;
            if (method === undefined || method === null) {
                method = O[iteratorSymbol];
                if (method === undefined || method === null)
                    throw new TypeErrorCtor("object is not async iterable");
                sync = true;
            }
            if (typeof method !== "function")
                throw new TypeErrorCtor("iterator method is not callable");
            var iter = method.call(O);
            if (sync) return wrapSyncIterator(iter);
            assertObject(iter, "iterator is not an object");
            if (isAsyncIteratorObject(iter)) return iter;
            var g = (async function*() {
                for await (var v of asyncIterableOf(iter)) yield v;
            })();
            return makeHelper(g);
        },
        writable: true, enumerable: false, configurable: true
    });

    ObjectCtor.defineProperty(AsyncIterator, "concat", {
        value: function concat() {
            var items = [];
            for (var i = 0; i < arguments.length; i++) items.push(arguments[i]);
            var g = (async function*() {
                for (var k = 0; k < items.length; k++) {
                    var iter = getAsyncIterator(items[k]);
                    for await (var v of asyncIterableOf(iter)) yield v;
                }
            })();
            return makeHelper(g);
        },
        writable: true, enumerable: false, configurable: true
    });

    ObjectCtor.defineProperty(globalObj, "AsyncIterator", {
        value: AsyncIterator,
        writable: true, enumerable: false, configurable: true
    });

    return AsyncIterator;
})
