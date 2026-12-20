// Flipware web installer: Sub-GHz region bundle lookup and resolution.
//
// Matches Momentum's web updater and qFlipper: fetches regional Sub-GHz bands
// from Flipper's region API, resolves the detected country (or falls back to
// the default bands with country code "JP"), and hands the normalized region
// data to protobuf.js for writing to /int/.region_data.
//
// SPDX-License-Identifier: GPL-3.0-or-later

export const REGION_API_URL = "https://update.flipperzero.one/regions/api/v0/bundle";
export const REGION_FILE_PATH = "/int/.region_data";
export const DEFAULT_COUNTRY = "JP";

/**
 * Fetch the Sub-GHz region bundle from Flipper's region API.
 * Returns the `success` payload: { bands, countries, country, default }.
 */
export async function fetchRegions(fetchFn = (...a) => fetch(...a)) {
  const res = await fetchFn(REGION_API_URL);
  if (!res.ok) {
    throw new Error(`Region API returned HTTP ${res.status}`);
  }
  const body = await res.json();
  if (body && body.error) {
    throw new Error(body.error.text || String(body.error));
  }
  if (!body || !body.success || typeof body.success !== "object") {
    throw new Error("Region API returned an unexpected response");
  }
  return body.success;
}

/**
 * Resolve the detected country's Sub-GHz bands, or fall back to the default
 * bands with country code "JP" when the country is missing or unknown.
 */
export function resolveRegion(regionData) {
  if (!regionData || !regionData.bands || typeof regionData.bands !== "object") {
    throw new Error("Region data is missing band definitions");
  }
  const detected = typeof regionData.country === "string" ? regionData.country : "";
  const countryBands =
    detected && regionData.countries && Array.isArray(regionData.countries[detected])
      ? regionData.countries[detected]
      : null;
  const countryCode = countryBands ? detected : DEFAULT_COUNTRY;
  const bandNames = countryBands || regionData.default;
  if (!Array.isArray(bandNames)) {
    throw new Error(`Region data has no bands for ${countryCode}`);
  }
  const bands = bandNames.map((name) => {
    const b = regionData.bands[name];
    if (!b || typeof b !== "object") {
      throw new Error(`Region data is missing band "${name}"`);
    }
    return {
      start: b.start,
      end: b.end,
      powerLimit: b.max_power,
      dutyCycle: b.duty_cycle,
    };
  });
  return { countryCode, bands };
}
