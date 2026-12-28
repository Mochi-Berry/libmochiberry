/* index.js = ESM mbjs (stackful asli); index.cjs = Node (stackless+N-API).
   Deklarasi di bawah gabungan keduanya; isNativeStackful true di mbjs,
   false di Node. */
export declare class Fiber {
  constructor(fn: (first: any) => any, opts?: { stackSize?: number });
  resume(value?: any): { done: boolean; value: any };
  readonly done: boolean;
  readonly result: any;
  stackUsed(): number;
  destroy(): void;
}
export declare function fiber(fn: (first: any) => any, opts?: { stackSize?: number }): Fiber;
export declare function yieldValue<T>(value?: T): any;
export { yieldValue as yield };
export declare function self(): number;
export interface GoHandle {
  id: number;
  readonly done: boolean;
  join(): any;
  cancel(): boolean;
  stackUsed(): number;
  destroy(): void;
}
export declare function go(fn: (arg: any) => any, arg?: any, opts?: { stackSize?: number }): GoHandle;
export declare function run(): number;
export declare function sleep(ms: number): void;
export declare function cancelled(): boolean;
export declare class CancelledError extends Error {}
export interface Chan {
  id: number;
  send(value: any): void;
  recv(): any;
  recvResult(): { done: boolean; value: any };
  trySend(value: any): boolean;
  tryRecv(): { ok: boolean; value?: any; done?: boolean };
  close(): void;
  destroy(): void;
}
export declare function chan(capacity?: number): Chan;
export declare const channel: typeof chan;
export declare function backend(): string;
export declare function resolveMode(): string;
export declare function overheadBytes(): number;
export declare function poolStats(): { pooled: number; bytes: number };
export declare const STACK: { TINY: number; SMALL: number; MED: number; LARGE: number };
export declare const MR: { OK: number; DONE: number; ERR: number; CANCELLED: number };
export declare const isNativeReady: () => boolean;
export declare const nativeError: () => Error | null;
/* Node (index.cjs) */
export declare function spawn<T>(fn: (...args: any[]) => any, ...args: any[]): any;
export declare function parallelMap<T, U>(items: T[], fn: (x: T, i: number) => U): U[];
export declare const native: any;
export declare const nativeInfo: (() => any) | null;
export declare const nativeParallelSum: ((total: number, parts: number) => number) | null;
export declare const isNativeStackful: boolean;
