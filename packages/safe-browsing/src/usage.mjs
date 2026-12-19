// Copyright 2026 Crescent Authors. MIT License.
// GET /usage: how many billed Web Risk calls this proxy made each day, for whoever holds its
// USAGE_KEY. Only totals: nothing about who asked or for what is kept anywhere. Without the key
// (or on a Worker that has none set) the address does not exist.
import { createHash, timingSafeEqual } from 'node:crypto';

export const USAGE_PATH = '/usage';
const MIN_KEY_LENGTH = 32;

const digest = (text) => createHash('sha256').update(text).digest();

export async function answerUsage(request, { key, usage }) {
  const given = /^Bearer (.+)$/.exec(request.headers.get('authorization') ?? '')?.[1] ?? '';
  const allowed = typeof key === 'string' && key.length >= MIN_KEY_LENGTH && timingSafeEqual(digest(given), digest(key));
  const headers = { 'cache-control': 'no-store' };
  if (!allowed || request.method !== 'GET') return new Response(null, { status: 404, headers });
  return Response.json(await usage(), { headers });
}
