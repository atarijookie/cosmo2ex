package main

import (
	"encoding/json"
	"net/http"
	"os"
	"path/filepath"
	"strings"

	"github.com/go-chi/chi/v5"
)

// Settings of the cartridge device (ce_pico_cart), stored in its settings dir. ce_cores reads them when CE_DD asks
// for the screenshot config (every 3 s), so a change works without restarting anything.
const (
	// 1 = CE_DD passes the host's keyboard / mouse / joystick (IKBD stream in ROM4 of the cartridge) to TOS.
	// Off by default; ce_cores reads it as IKBD_EMULATION in getScreenShotConfig().
	cartSettingIkbdEmulation = "IKBD_EMULATION"
)

type CartSettings struct {
	IkbdEmulation *int `json:"ikbd_emulation,omitempty"`
}

// cartDeviceDir - the settings dir of the device in the URL, "" when the MAC isn't valid
func cartDeviceDir(r *http.Request) string {
	mac := strings.ToUpper(stripMACColons(chi.URLParam(r, "mac")))
	if !isValidMACFormat(mac) || mac == "000000000000" {
		return ""
	}
	return filepath.Join(getSettingsDir(), mac)
}

func (s *Server) handleGetCartSettings(w http.ResponseWriter, r *http.Request) {
	logDebugf("handleGetCartSettings %s %s", r.Method, r.URL.Path)

	deviceDir := cartDeviceDir(r)
	if deviceDir == "" {
		http.Error(w, "invalid MAC address", http.StatusBadRequest)
		return
	}

	writeJSON(w, http.StatusOK, map[string]int{
		"ikbd_emulation": readSettingIntDefault(deviceDir, cartSettingIkbdEmulation, 0),
	})
}

func (s *Server) handlePutCartSettings(w http.ResponseWriter, r *http.Request) {
	logDebugf("handlePutCartSettings %s %s", r.Method, r.URL.Path)

	deviceDir := cartDeviceDir(r)
	if deviceDir == "" {
		http.Error(w, "invalid MAC address", http.StatusBadRequest)
		return
	}

	var payload CartSettings
	if err := json.NewDecoder(r.Body).Decode(&payload); err != nil {
		http.Error(w, "invalid request body", http.StatusBadRequest)
		return
	}
	if payload.IkbdEmulation == nil {
		http.Error(w, "no setting given", http.StatusBadRequest)
		return
	}
	if !isZeroOrOne(*payload.IkbdEmulation) {
		http.Error(w, "values must be 0 or 1", http.StatusBadRequest)
		return
	}

	if err := os.MkdirAll(deviceDir, 0o755); err != nil {
		logErrorf("handlePutCartSettings - error creating directory %s: %v", deviceDir, err)
		http.Error(w, "cannot create device directory", http.StatusInternalServerError)
		return
	}

	if err := writeSettingInt(deviceDir, cartSettingIkbdEmulation, *payload.IkbdEmulation); err != nil {
		http.Error(w, "cannot write setting", http.StatusInternalServerError)
		return
	}

	w.WriteHeader(http.StatusNoContent)
}
