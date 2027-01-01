import QtQuick

// Asks open-meteo.com for the weather. It is free and needs no account. Until someone types a city
// nothing is sent there. Then it gets the letters typed so far, to find the city, and after that
// the position of the chosen city, every half hour while the weather shows in the taskbar.
QtObject {
    id: weather
    property string city
    property real latitude: 0
    property real longitude: 0
    property bool wanted: false            // someone is looking, or it shows in the taskbar
    readonly property bool set: city.length > 0
    readonly property bool imperial: Qt.locale().measurementSystem === Locale.ImperialUSSystem
    property var now: null                 // {temperature, code, day}
    property var hours: []                 // [{time, temperature, code, day}]
    property var days: []                  // [{date, high, low, code}]
    property string trouble                // "", "offline", or "busy": the service answers, but with no weather (too many people ask)
    property double loadedAt: 0
    property string server: "https://api.open-meteo.com"
    property string finder: "https://geocoding-api.open-meteo.com"

    function get(url, done) {
        const x = new XMLHttpRequest()
        x.onreadystatechange = () => {
            if (x.readyState !== XMLHttpRequest.DONE) return
            let data = null
            try { if (x.status === 200) data = JSON.parse(x.responseText) } catch (e) { }
            done(data, data ? "" : x.status > 0 ? "busy" : "offline")
        }
        x.open("GET", url); x.send()
    }
    function find(name, done) {            // done([{name, region, latitude, longitude}], ), or done(null, trouble)
        get(finder + "/v1/search?count=6&language=" + Qt.locale().name.split("_")[0] + "&name=" + encodeURIComponent(name), (data, problem) =>
            done(data ? (data.results ?? []).map(r => ({ name: r.name, region: [r.admin1, r.country].filter(s => s && s !== r.name).join(", "), latitude: r.latitude, longitude: r.longitude })) : null, problem))
    }
    property int asked: 0
    function load() {
        if (!set) return
        const mine = ++asked               // an answer for a city that was changed meanwhile doesn't count
        get(server + "/v1/forecast?latitude=" + latitude + "&longitude=" + longitude + "&current=temperature_2m,weather_code,is_day&hourly=temperature_2m,weather_code,is_day"
            + "&daily=temperature_2m_max,temperature_2m_min,weather_code&timezone=auto&forecast_days=6" + (imperial ? "&temperature_unit=fahrenheit" : ""), (data, problem) => {
            if (mine !== asked) return
            if (!data || !data.current) { trouble = problem || "busy"; return }
            const c = data.current, h = data.hourly, d = data.daily
            now = { temperature: c.temperature_2m, code: c.weather_code, day: c.is_day === 1 }
            // the times are those of the place itself, written like "2026-12-31T14:00", so compare them as text
            const from = h.time.findIndex(t => t > c.time)
            hours = h.time.slice(from, from + 6).map((t, i) => ({ time: t, temperature: h.temperature_2m[from + i], code: h.weather_code[from + i], day: h.is_day[from + i] === 1 }))
            days = d.time.map((t, i) => ({ date: t, high: d.temperature_2m_max[i], low: d.temperature_2m_min[i], code: d.weather_code[i] }))
            trouble = ""; loadedAt = Date.now()
        })
    }
    function refresh() { if (set && Date.now() - loadedAt > 15 * 60000) load() }
    signal chosen()
    function choose(place) { city = place.name; latitude = place.latitude; longitude = place.longitude; now = null; hours = []; days = []; loadedAt = 0; trouble = ""; clock.restart(); chosen() }
    function forget() { asked++; latitude = 0; longitude = 0; city = ""; now = null; hours = []; days = []; loadedAt = 0; trouble = "" }

    // what the numbers mean: https://open-meteo.com/en/docs (WMO weather codes)
    function kind(code) { return code <= 1 ? "clear" : code === 2 ? "partly" : code === 3 ? "cloudy" : code <= 48 ? "fog" : code <= 67 || (code >= 80 && code <= 82) ? "rain" : code <= 77 || code === 85 || code === 86 ? "snow" : "storm" }
    function icon(code, day) { const k = kind(code); return "windi-weather-" + k + (!day && (k === "clear" || k === "partly") ? "-night" : "") }
    function words(code, day) {
        switch (kind(code)) {
        case "clear": return day ? i18n("Sunny") : i18n("Clear")
        case "partly": return i18n("Partly cloudy")
        case "cloudy": return i18n("Cloudy")
        case "fog": return i18n("Fog")
        case "rain": return code <= 57 ? i18n("Drizzle") : i18n("Rain")
        case "snow": return i18n("Snow")
        default: return i18n("Thunderstorm")
        }
    }
    function degrees(t) { return Math.round(t) + "°" }

    property Timer clock: Timer { interval: weather.trouble === "offline" ? 2 * 60000 : weather.trouble === "busy" ? 10 * 60000 : 30 * 60000; repeat: true; running: weather.set && weather.wanted; triggeredOnStart: true; onTriggered: weather.load() }
}
