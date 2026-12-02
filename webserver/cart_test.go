package main

import (
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/go-chi/chi/v5"
)

func TestCartSettings(t *testing.T) {
	settings := t.TempDir()
	t.Setenv("SETTINGS_DIR", settings)

	s := &Server{}
	const mac = "2c:cf:67:c4:b1:e5" // lower case in the URL - stored in the upper case dir of ce_cores
	deviceDir := filepath.Join(settings, "2CCF67C4B1E5")

	call := func(method, urlMac, body string) (int, map[string]int) {
		t.Helper()
		rc := chi.NewRouteContext()
		rc.URLParams.Add("mac", urlMac)
		r := httptest.NewRequest(method, "/cart/x/settings", strings.NewReader(body))
		r = r.WithContext(context.WithValue(r.Context(), chi.RouteCtxKey, rc))
		w := httptest.NewRecorder()
		var resp map[string]int
		if method == http.MethodGet {
			s.handleGetCartSettings(w, r)
			if w.Code == http.StatusOK {
				if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
					t.Fatal(err)
				}
			}
		} else {
			s.handlePutCartSettings(w, r)
		}
		return w.Code, resp
	}

	// nothing stored - off
	if code, got := call(http.MethodGet, mac, ""); code != http.StatusOK || got["ikbd_emulation"] != 0 {
		t.Fatalf("default: %d %v, want 200 and 0", code, got)
	}

	if code, _ := call(http.MethodPut, mac, `{"ikbd_emulation":1}`); code != http.StatusNoContent {
		t.Fatalf("PUT 1: %d", code)
	}
	if b, err := os.ReadFile(filepath.Join(deviceDir, cartSettingIkbdEmulation)); err != nil || string(b) != "1" {
		t.Fatalf("stored %q %v, want \"1\"", b, err)
	}
	if code, got := call(http.MethodGet, mac, ""); code != http.StatusOK || got["ikbd_emulation"] != 1 {
		t.Fatalf("after PUT 1: %d %v", code, got)
	}

	if code, _ := call(http.MethodPut, mac, `{"ikbd_emulation":0}`); code != http.StatusNoContent {
		t.Fatalf("PUT 0: %d", code)
	}
	if code, got := call(http.MethodGet, mac, ""); got["ikbd_emulation"] != 0 {
		t.Fatalf("after PUT 0: %d %v", code, got)
	}

	for _, bad := range []struct{ mac, body string }{
		{mac, `{"ikbd_emulation":2}`},
		{mac, `{}`},
		{mac, `nope`},
		{"../etc", `{"ikbd_emulation":1}`},
		{"00:00:00:00:00:00", `{"ikbd_emulation":1}`},
	} {
		if code, _ := call(http.MethodPut, bad.mac, bad.body); code != http.StatusBadRequest {
			t.Errorf("PUT %s %s: %d, want 400", bad.mac, bad.body, code)
		}
	}
}
