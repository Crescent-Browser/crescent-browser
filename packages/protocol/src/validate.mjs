// Copyright 2026 Crescent Authors. MIT License.
// A small JSON Schema (2020-12 subset) validator so the schemas in ../schema are executable without any
// dependency: type, enum, const, pattern, minimum, maximum, minLength, maxLength, minItems, maxItems, uniqueItems,
// items, required, properties, additionalProperties, maxProperties, propertyNames (pattern), oneOf, anyOf, allOf, and local "$ref".
// maxLength/minLength count Unicode code points as JSON Schema does; "x-maxBytes"/"x-minBytes" are this contract's UTF-8 byte limits.
// `registry` maps a schema file name ("envelope.json") to its parsed document, for cross-file $ref.
export function validate(schema, value, registry = {}, root = schema, path = '') {
  const errors = [];
  const fail = (m) => errors.push(`${path || '/'}: ${m}`);
  const sub = (s, v, p) => validate(s, v, registry, root, p);
  if (schema.$ref) {
    const [file, pointer = ''] = schema.$ref.split('#');
    const doc = file ? registry[file] : root;
    const name = pointer.replace(/^\/\$defs\//, '');
    const target = doc && (pointer ? doc.$defs?.[name] : doc);
    if (!target) { fail(`unresolved ${schema.$ref}`); return errors; }
    return validate(target, value, registry, doc, path);
  }
  const typeOf = (v) => (v === null ? 'null' : Array.isArray(v) ? 'array' : Number.isInteger(v) ? 'integer' : typeof v);
  if (schema.type) {
    const types = Array.isArray(schema.type) ? schema.type : [schema.type];
    const t = typeOf(value);
    if (!types.includes(t) && !(t === 'integer' && types.includes('number'))) { fail(`expected ${types.join('|')}, got ${t}`); return errors; }
  }
  if ('const' in schema && JSON.stringify(schema.const) !== JSON.stringify(value)) fail(`must equal ${JSON.stringify(schema.const)}`);
  if (schema.enum && !schema.enum.some((e) => JSON.stringify(e) === JSON.stringify(value))) fail(`must be one of ${JSON.stringify(schema.enum)}`);
  if (typeof value === 'string') {
    if (schema.pattern && !new RegExp(schema.pattern, 'u').test(value)) fail(`does not match ${schema.pattern}`);
    const points = [...value].length;
    if (schema.minLength !== undefined && points < schema.minLength) fail('too short');
    if (schema.maxLength !== undefined && points > schema.maxLength) fail('too long');
    const bytes = Buffer.byteLength(value, 'utf8');
    if (schema['x-minBytes'] !== undefined && bytes < schema['x-minBytes']) fail('too short (bytes)');
    if (schema['x-maxBytes'] !== undefined && bytes > schema['x-maxBytes']) fail('too long (bytes)');
  }
  if (typeof value === 'number') {
    if (schema.minimum !== undefined && value < schema.minimum) fail(`below ${schema.minimum}`);
    if (schema.maximum !== undefined && value > schema.maximum) fail(`above ${schema.maximum}`);
  }
  if (Array.isArray(value)) {
    if (schema.minItems !== undefined && value.length < schema.minItems) fail('too few items');
    if (schema.maxItems !== undefined && value.length > schema.maxItems) fail('too many items');
    if (schema.uniqueItems && new Set(value.map((v) => JSON.stringify(v))).size !== value.length) fail('items not unique');
    if (schema.items) value.forEach((v, i) => errors.push(...sub(schema.items, v, `${path}/${i}`)));
  }
  if (value !== null && typeof value === 'object' && !Array.isArray(value)) {
    const has = (o, k) => Object.prototype.hasOwnProperty.call(o, k);
    for (const r of schema.required ?? []) if (!has(value, r)) fail(`missing ${r}`);
    if (schema.maxProperties !== undefined && Object.keys(value).length > schema.maxProperties) fail('too many properties');
    if (schema.propertyNames?.pattern) for (const k of Object.keys(value)) if (!new RegExp(schema.propertyNames.pattern, 'u').test(k)) fail(`property name ${k} does not match`);
    for (const [k, v] of Object.entries(value)) {
      if (schema.properties && has(schema.properties, k)) errors.push(...sub(schema.properties[k], v, `${path}/${k}`));
      else if (schema.additionalProperties === false) fail(`unexpected ${k}`);
      else if (schema.additionalProperties && typeof schema.additionalProperties === 'object') errors.push(...sub(schema.additionalProperties, v, `${path}/${k}`));
    }
  }
  if (schema.allOf) for (const s of schema.allOf) errors.push(...sub(s, value, path));
  if (schema.anyOf && !schema.anyOf.some((s) => sub(s, value, path).length === 0)) fail('matches none of anyOf');
  if (schema.oneOf) {
    const n = schema.oneOf.filter((s) => sub(s, value, path).length === 0).length;
    if (n !== 1) fail(`matches ${n} of oneOf, expected 1`);
  }
  return errors;
}
