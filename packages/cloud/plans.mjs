// Copyright 2026 Crescent Authors. MIT License.

const GB = 1_000_000_000;

export const PLANS = Object.freeze({
  cloud: Object.freeze({ name: 'Crescent Cloud', monthlyCents: 199, annualCents: 1999, devices: 2, bytes: GB }),
  'cloud-plus': Object.freeze({ name: 'Crescent Cloud Plus', monthlyCents: 699, annualCents: 6999, devices: 6, bytes: 25 * GB }),
});

// Prices are USD. Only the account service may map provider price IDs to these SKUs.
export function validateBillingUpdate(update) {
  const { revision, plan, interval, state, paidThrough } = update;
  if (!Number.isSafeInteger(revision) || revision <= 0 ||
      typeof plan !== 'string' || !Object.hasOwn(PLANS, plan) || !['month', 'year'].includes(interval) ||
      !['active', 'lapsed'].includes(state) || !Number.isSafeInteger(paidThrough) || paidThrough < 0) {
    throw new TypeError('invalid hosted billing update');
  }
  return { revision, plan, interval, state, paidThrough };
}
