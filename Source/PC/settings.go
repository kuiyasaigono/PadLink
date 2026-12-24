package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"log"
	"mime"
	"net/http"
	"os"
	"path/filepath"
	"sync"
	"time"
)

const localHost = "127.0.0.1:32146"
const maxSettings = 256

type levels struct {
	Volume int `json:"volume"`
	Tone   int `json:"tone"`
}

type controls struct {
	mu             sync.Mutex
	active         levels
	window         time.Time
	updates, saves int
}

var adjustment = controls{active: levels{100, 100}}
var errSettings = errors.New("invalid settings")

// Decode one flat object. Reject duplicates, null, unknown keys, fractions,
// missing fields, and extra objects, even if the first object was valid.
func decodeLevels(body []byte) (levels, bool, error) {
	var v levels
	var save bool
	dec := json.NewDecoder(bytes.NewReader(body))
	dec.UseNumber()
	if tok, err := dec.Token(); err != nil || tok != json.Delim('{') {
		return levels{}, false, errSettings
	}
	seen := make(map[string]bool, 3)
	for dec.More() {
		key, err := dec.Token()
		name, ok := key.(string)
		if err != nil || !ok || seen[name] {
			return levels{}, false, errSettings
		}
		seen[name] = true
		val, err := dec.Token()
		if err != nil {
			return levels{}, false, errSettings
		}
		switch name {
		case "volume", "tone":
			number, ok := val.(json.Number)
			if !ok {
				return levels{}, false, errSettings
			}
			n, err := number.Int64()
			if err != nil || n < 0 || n > 400 || (name == "tone" && n > 100) {
				return levels{}, false, errSettings
			}
			if name == "volume" {
				v.Volume = int(n)
			} else {
				v.Tone = int(n)
			}
		case "save":
			save, ok = val.(bool)
			if !ok {
				return levels{}, false, errSettings
			}
		default:
			return levels{}, false, errSettings
		}
	}
	if tok, err := dec.Token(); err != nil || tok != json.Delim('}') || !seen["volume"] || !seen["tone"] {
		return levels{}, false, errSettings
	}
	if _, err := dec.Token(); err != io.EOF {
		return levels{}, false, errSettings
	}
	return v, save, nil
}

func configFile() (string, error) {
	base, err := os.UserConfigDir()
	if err != nil {
		return "", err
	}
	return filepath.Join(base, "PadLink", "pc04.json"), nil
}

func loadLevels() levels {
	def := levels{100, 100}
	path, err := configFile()
	if err != nil {
		return def
	}
	f, err := os.Open(path)
	if err != nil {
		return def
	}
	defer f.Close()
	buf, err := io.ReadAll(io.LimitReader(f, maxSettings+1))
	if err != nil || len(buf) > maxSettings {
		return def
	}
	v, _, err := decodeLevels(buf)
	if err != nil {
		log.Print("Ignoring invalid PadLink preferences")
		return def
	}
	return v
}

func persistLevels(v levels) error {
	path, err := configFile()
	if err != nil {
		return err
	}
	dir := filepath.Dir(path)
	if err = os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	tmp, err := os.CreateTemp(dir, "pc04-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	err = json.NewEncoder(tmp).Encode(v)
	if err == nil {
		err = tmp.Sync()
	}
	if closeErr := tmp.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	return os.Rename(tmp.Name(), path)
}

func (c *controls) apply(v levels, save bool) (int, string) {
	c.mu.Lock()
	defer c.mu.Unlock()
	now := time.Now()
	if now.Sub(c.window) >= time.Second {
		c.window = now
		c.updates = 0
		c.saves = 0
	}
	if c.updates >= 40 || (save && c.saves >= 4) {
		return http.StatusTooManyRequests, "settings rate limit"
	}
	c.updates++
	if save {
		c.saves++
		if err := persistLevels(v); err != nil {
			return http.StatusInternalServerError, "could not save settings"
		}
	}
	c.active = v
	return http.StatusOK, ""
}

func (c *controls) handle(w http.ResponseWriter, r *http.Request) {
	var v levels
	switch r.Method {
	case http.MethodGet:
		c.mu.Lock()
		v = c.active
		c.mu.Unlock()
	case http.MethodPost:
		if r.Host != localHost || len(r.Header.Values("Origin")) != 1 || r.Header.Get("Origin") != "http://"+localHost {
			http.Error(w, "same origin required", http.StatusForbidden)
			return
		}
		typ, params, err := mime.ParseMediaType(r.Header.Get("Content-Type"))
		if err != nil || len(r.Header.Values("Content-Type")) != 1 || typ != "application/json" || (len(params) > 0 && !(len(params) == 1 && (params["charset"] == "utf-8" || params["charset"] == "UTF-8"))) {
			http.Error(w, "JSON required", http.StatusUnsupportedMediaType)
			return
		}
		if r.ContentLength > maxSettings {
			http.Error(w, "settings too large", http.StatusRequestEntityTooLarge)
			return
		}
		buf, err := io.ReadAll(http.MaxBytesReader(w, r.Body, maxSettings))
		if err != nil {
			var overflow *http.MaxBytesError
			if errors.As(err, &overflow) {
				http.Error(w, "settings too large", http.StatusRequestEntityTooLarge)
			} else {
				http.Error(w, "invalid body", http.StatusBadRequest)
			}
			return
		}
		var save bool
		v, save, err = decodeLevels(buf)
		if err != nil {
			http.Error(w, "invalid settings", http.StatusBadRequest)
			return
		}
		if status, msg := c.apply(v, save); status != http.StatusOK {
			http.Error(w, msg, status)
			return
		}
	default:
		http.Error(w, "GET or POST only", http.StatusMethodNotAllowed)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(v)
}
