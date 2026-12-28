;(function(Array, TypeError, Symbol·asyncIterator, Object·defineProperty, Symbol·iterator, call) {
    "use strict" // result.length=i should throw if .length is not writable
    return async function fromAsync(arrayLike, mapFn=undefined, thisArg=undefined) {
        if (mapFn !== undefined && typeof mapFn !== "function") throw new TypeError("not a function")
        let result, i = 0, isConstructor = typeof this === "function"
        let sync = false, method = arrayLike[Symbol·asyncIterator]
        if (method == null) sync = true, method = arrayLike[Symbol·iterator]
        if (method == null) {
            let {length} = arrayLike
            length = +length || 0
            result = isConstructor ? new this(length) : Array(length)
            while (i < length) {
                let value = arrayLike[i]
                if (sync) value = await value
                if (mapFn) value = await call(thisArg, mapFn, value, i)
                Object·defineProperty(result, i++, {value, configurable: true, writable: true, enumerable: true})
            }
        } else {
            const iter = call(arrayLike, method)
            try {
                result = isConstructor ? new this() : Array()
                for (;;) {
                    let {value, done} = await iter.next()
                    if (done) break
                    if (sync) value = await value
                    if (mapFn) value = await call(thisArg, mapFn, value, i)
                    Object·defineProperty(result, i++, {value, configurable: true, writable: true, enumerable: true})
                }
            } catch (e) {
                // AsyncIteratorClose on abrupt completion only: an exhausted
                // iterator is never closed. The return() result is awaited,
                // and errors from closing never replace the original error.
                try {
                    const ret = iter != null ? iter.return : undefined
                    if (ret != null) await call(iter, ret)
                } catch (ignored) {}
                throw e
            }
        }
        result.length = i
        return result
    }
})
