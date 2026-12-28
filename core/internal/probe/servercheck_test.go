package probe

import (
	"context"
	"net/http"
	"net/http/httptest"
	"reflect"
	"regexp"
	"testing"
)

func checkServer(t *testing.T) *httptest.Server {
	t.Helper()
	mux := http.NewServeMux()
	mux.HandleFunc("/bulk", func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write(make([]byte, checkBulkBytes))
	})
	mux.HandleFunc("/short", func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write(make([]byte, 16*1024))
	})
	mux.HandleFunc("/ok", func(w http.ResponseWriter, _ *http.Request) { w.WriteHeader(http.StatusNoContent) })
	mux.HandleFunc("/login", func(w http.ResponseWriter, _ *http.Request) { w.WriteHeader(http.StatusForbidden) })
	mux.HandleFunc("/refused", func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte("<p>Gemini isn't currently supported in your country.</p>"))
	})
	mux.HandleFunc("/country", func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte(`{"v7udBe":"","vXmutd":"%.@.\"RU\",\"ZZ\",\"qHH+GA\\u003d\\u003d\"]","wM456e":false}`))
	})
	mux.HandleFunc("/down", func(w http.ResponseWriter, _ *http.Request) { w.WriteHeader(http.StatusBadGateway) })
	srv := httptest.NewServer(mux)
	t.Cleanup(srv.Close)
	return srv
}

// The list and its order are the server list's columns (Configs::kCheckServices in the GUI),
// and the journal's keys (TestRunner.cpp).
func TestCheckServicesList(t *testing.T) {
	want := []string{"YouTube", "Instagram", "Facebook", "WhatsApp", "Telegram", "X", "Gemini", "ChatGPT"}
	var got []string
	for _, svc := range checkServices {
		got = append(got, svc.Name)
	}
	if !reflect.DeepEqual(got, want) {
		t.Fatalf("got %v, want %v", got, want)
	}
}

func TestServerCheck(t *testing.T) {
	srv := checkServer(t)
	// Gemini's own rule for the country it sees, wherever it stands in the list.
	var geminiCountry *regexp.Regexp
	for _, svc := range checkServices {
		if svc.Name == "Gemini" {
			geminiCountry = svc.Country
		}
	}
	if geminiCountry == nil {
		t.Fatal("Gemini has no country rule")
	}
	dead := httptest.NewServer(http.NotFoundHandler())
	dead.Close() // refuses connections

	cases := []struct {
		name     string
		bulk     []string
		services []checkService
		state    string
		failed   []string
	}{
		{"all pass", []string{srv.URL + "/bulk"},
			[]checkService{{Name: "A", URL: srv.URL + "/ok"}, {Name: "B", URL: srv.URL + "/login"}}, CheckOK, nil},
		{"second bulk target passes", []string{dead.URL + "/bulk", srv.URL + "/bulk"},
			[]checkService{{Name: "A", URL: srv.URL + "/ok"}}, CheckOK, nil},
		{"short volume is blocked", []string{srv.URL + "/short"},
			[]checkService{{Name: "A", URL: srv.URL + "/ok"}}, CheckBlocked, nil},
		{"no volume is blocked", []string{dead.URL + "/bulk"},
			[]checkService{{Name: "A", URL: srv.URL + "/ok"}}, CheckBlocked, nil},
		{"one service down", []string{srv.URL + "/bulk"},
			[]checkService{{Name: "A", URL: srv.URL + "/ok"}, {Name: "B", URL: srv.URL + "/down"}, {Name: "C", URL: dead.URL + "/"}}, CheckService, []string{"B", "C"}},
		{"refusal page is not the service", []string{srv.URL + "/bulk"},
			[]checkService{{Name: "A", URL: srv.URL + "/refused", Refused: []string{"supported in your country"}},
				{Name: "B", URL: srv.URL + "/refused"}}, CheckService, []string{"A"}},
		{"a country the service does not serve", []string{srv.URL + "/bulk"},
			[]checkService{{Name: "A", URL: srv.URL + "/country", Country: geminiCountry, Closed: []string{"RU"}},
				{Name: "B", URL: srv.URL + "/country", Country: geminiCountry, Closed: []string{"BY"}},
				{Name: "C", URL: srv.URL + "/ok", Country: geminiCountry, Closed: []string{"RU"}}}, CheckService, []string{"A"}},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			got := runServerCheck(context.Background(), srv.Client(), tc.bulk, tc.services)
			if got.State != tc.state || !reflect.DeepEqual(got.Failed, tc.failed) {
				t.Fatalf("got %s %v, want %s %v", got.State, got.Failed, tc.state, tc.failed)
			}
			if tc.state != CheckBlocked && len(got.Services) != len(tc.services) {
				t.Fatalf("services %v", got.Services)
			}
			if tc.state != CheckBlocked && got.BulkBytes != checkBulkBytes {
				t.Fatalf("bulk bytes %d", got.BulkBytes)
			}
		})
	}
}
