// @file index.js
// @brief The Clay settings page, and the settings sent to the watch when it asks
//
// @author Thomas Winkler (tew42)
// @date September 3, 2026

var Clay = require('@rebble/clay');
var clayConfig = require('./config.json');
var hexColors = require('pebble-clay-color');

// The watch asks for its settings on every start; Clay only sends them when the page closes.
// Clay has no reader for what it saved, so this reads its private 'clay-settings' key.
// The watch's overrun choice is saved where the page has none, so the page shows it.
Pebble.addEventListener('appmessage', function(e) {
    var stored = null;
    try {
        stored = JSON.parse(localStorage.getItem('clay-settings'));
    } catch (err) {
        console.log('Timer++: the saved settings could not be read: ' + err);
    }
    var overrun = (e && e.payload) ? e.payload.overrunChrono : undefined;
    if (overrun !== undefined && !(stored && stored.hasOwnProperty('overrunChrono'))) {
        clay.setSettings('overrunChrono', !!overrun);
        stored = stored || {};
        stored.overrunChrono = !!overrun;
    }
    if (!stored) {
        // nothing has been saved, or Clay's key has moved
        console.log('Timer++: nothing saved to answer the watch with');
        return;
    }
    Pebble.sendAppMessage(Clay.prepareSettingsForAppMessage(stored), function() {
        console.log('Timer++: answered the watch with the saved settings');
    }, function(e) {
        console.log('Timer++: could not answer the watch: ' + JSON.stringify(e));
    });
});

var clay = new Clay(clayConfig, function() {
    var clayConfig = this;
    // Clay stringifies this function into the page, so nothing else in this file is in scope.
    var NEVER = 255;  // must match SETTINGS_NEVER in src/c/settings.h
    var SEC_IN_MIN = 60;

    // Where the two thresholds overlap the watch takes the coarser mode, so a ten second threshold
    // at or beyond the minute one does nothing; the page shows that as Never.
    function resolveThresholdOverlap() {
        var tenSecond = clayConfig.getItemByMessageKey("tenSecondUpdatesAbove");
        var minute = clayConfig.getItemByMessageKey("minuteUpdatesAbove");
        if (!tenSecond || !minute) {
            return;
        }
        // a select's get() returns a string, or a number where serializeValueAs is "integer"
        var tenSecondValue = parseInt(tenSecond.get(), 10);
        var minuteValue = parseInt(minute.get(), 10);
        if (tenSecondValue === NEVER || minuteValue === NEVER) {
            return;  // neither mode can crowd the other out
        }
        if (tenSecondValue >= minuteValue * SEC_IN_MIN) {
            tenSecond.set(String(NEVER));
        }
    }

    // Coarse mode offers only these; otherwise anything but black and white, which take the
    // default green. Must match COARSE_PAIRS and settings_accent_rgb in src/c/settings.c.
    var COARSE_ACCENTS = [
        0x00aaaa, 0x00ff00, 0x5555ff, 0xaa5555, 0x55aa55, 0xaa55aa, 0xaaaa00, 0xff5500,
        0xff00ff, 0xff5555, 0x5555aa, 0x00aaff, 0xaa55ff, 0x00aa00, 0xff00aa, 0x55aaaa,
        0xff55aa, 0xffaa00, 0xaa00aa, 0x55ff00, 0x55aaff, 0xaa00ff, 0xff55ff, 0xffaa55
    ];
    // The accent each of the 64 colors becomes in coarse mode, 'a' to 'x', indexed by rrggbb.
    // Must match COARSE_MOVES in src/c/settings.c; both come from tools/hosttest/gen_palette.js.
    var COARSE_MOVES = "bkkcnakcnealbbbpdskcekkcneputtbpddsvddfmggputttpjjoihjqwrxjwggrb";
    var DEFAULT_ACCENT = 0x00ff00;  // must match SETTINGS_TIMER_RGB_DEFAULT in src/c/settings.h

    // rrggbb of Pebble's two-bit levels, the top of each byte as GColorFromHEX takes them
    function colorIndex(value) {
        return ((value >> 18) & 0x30) | ((value >> 12) & 0x0c) | ((value >> 6) & 0x03);
    }

    // The color a pick becomes in a palette: itself if the palette offers it, otherwise its move
    function accentFor(value, coarse) {
        var index = colorIndex(value);
        if (coarse) {
            return COARSE_ACCENTS[COARSE_MOVES.charCodeAt(index) - 97];
        }
        if (index === 0x00 || index === 0x3f) {
            return DEFAULT_ACCENT;
        }
        return [index >> 4, index >> 2, index].reduce(function(sum, c) {
            return sum * 256 + (c & 3) * 0x55;
        }, 0);
    }

    // Whether either coarse update mode is on, which decides the palette
    function coarse() {
        return ["tenSecondUpdatesAbove", "minuteUpdatesAbove"].some(function(key) {
            var item = clayConfig.getItemByMessageKey(key);
            return !!item && parseInt(item.get(), 10) !== NEVER;
        });
    }

    // Offer each picker only the colors the palette in force offers, and move a pick it does not
    // Swatches are only hidden, so switching palettes does not shuffle what is left.
    function applyPalette(pickers) {
        var inForce = coarse();
        pickers.forEach(function(entry) {
            var boxes = entry.picker.querySelectorAll(".color-box[data-value]");
            for (var ii = 0; ii < boxes.length; ii++) {
                var value = parseInt(boxes[ii].getAttribute("data-value"), 10);
                boxes[ii].style.visibility = (accentFor(value, inForce) === value) ? "" : "hidden";
            }
            var current = parseInt(entry.item.get(), 10);
            var moved = accentFor(current, inForce);
            if (moved !== current) {
                entry.item.set(moved);
            }
        });
    }

    function colorPickers() {
        var pickers = [];
        ["timerColor", "chronoColor"].forEach(function(key) {
            var item = clayConfig.getItemByMessageKey(key);
            if (item && item.$element && item.$element[0]) {
                pickers.push({item: item, picker: item.$element[0]});
            }
        });
        return pickers;
    }

    clayConfig.on(clayConfig.EVENTS.AFTER_BUILD, function() {
        var pickers = colorPickers();
        // the overlap first, since it can switch a threshold the palette follows
        function followThresholds() {
            resolveThresholdOverlap();
            applyPalette(pickers);
        }
        followThresholds();
        ["tenSecondUpdatesAbove", "minuteUpdatesAbove"].forEach(function(key) {
            var item = clayConfig.getItemByMessageKey(key);
            if (item) {
                item.on("change", followThresholds);
            }
        });
    });
});
hexColors(clay);
