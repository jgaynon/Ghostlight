// HTTP(S) requests that parse the JSON reply straight from the connection.
#include "app.h"
#include "paced_client.h"

int httpJson(const HttpJsonRequest& request, JsonDocument& doc) {
  if (WiFi.status() != WL_CONNECTED) return HTTPC_ERROR_NOT_CONNECTED;

  bool https = strncmp(request.url, "https://", 8) == 0;
  WiFiClientSecure secureClient;
  WiFiClient plainClient;
  if (https) secureClient.setInsecure();

  HTTPClient http;
  http.useHTTP10(true);  // HTTP/1.0 means no chunked encoding, so the stream is plain JSON
  http.setTimeout(8000);
  http.setConnectTimeout(5000);
  bool started = https ? http.begin(secureClient, request.url) : http.begin(plainClient, request.url);
  if (!started) return HTTPC_ERROR_CONNECTION_REFUSED;
  for (int i = 0; i < 2; i++) {
    const char* value = request.headerValue[i];
    if (request.headerName[i] && value && value[0]) http.addHeader(request.headerName[i], value);
  }
  if (request.password && request.password[0]) http.setAuthorization(request.user ? request.user : "", request.password);
  if (request.replyHeader) {
    const char* wanted[] = {request.replyHeader};
    http.collectHeaders(wanted, 1);
  }

  MemNow before = memNow();
  char host[17];
  urlHost(request.url, host, sizeof(host));
  int code;
  if (request.body) {
    http.addHeader("Content-Type", request.bodyType);
    code = http.POST((uint8_t*)request.body, strlen(request.body));
  } else {
    code = http.GET();
  }
  if (code > 0 && request.replyHeader) {
    strlcpy(request.replyValue, http.header(request.replyHeader).c_str(), request.replyValueSize);
  }
  if (code != HTTP_CODE_OK) {
    memTraceFrom(before, TRACE_FAIL, host, code);
    http.end();
    return code;
  }

  PacedClient reply(http.getStream());  // waits sleep instead of spinning: paced_client.h
  DeserializationError err = request.filter
    ? deserializeJson(doc, reply, DeserializationOption::Filter(*request.filter))
    : deserializeJson(doc, reply);
  http.end();
  if (err) {
    Serial.printf("%s: bad JSON: %s\n", host, err.c_str());
    memTraceFrom(before, TRACE_FAIL, host, HTTP_JSON_BAD_REPLY - (int)err.code());  // -101 and down: ArduinoJson's reason
    return HTTP_JSON_BAD_REPLY;
  }
  memTraceFrom(before, TRACE_GET, host, (int32_t)(millis() - before.ms));
  return HTTP_CODE_OK;
}

int httpGetJson(const char* url, JsonDocument& doc, const char* authorization, const JsonDocument* filter,
                const char* authHeader) {
  HttpJsonRequest request;
  request.url = url;
  request.filter = filter;
  request.headerName[0] = authHeader;
  request.headerValue[0] = authorization;
  return httpJson(request, doc);
}

void httpBaseUrl(const char* in, char* out, size_t size) {
  const char* scheme = "http://";
  if (strncmp(in, "https://", 8) == 0) {
    scheme = "https://";
    in += 8;
  } else if (strncmp(in, "http://", 7) == 0) {
    in += 7;
  }
  snprintf(out, size, "%s%.*s", scheme, (int)strcspn(in, "/"), in);
}

String urlEncode(const char* s) {
  String out;
  for (; *s; s++) {
    char c = *s;
    if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += c;
    } else {
      char hex[4];
      snprintf(hex, sizeof(hex), "%%%02X", (unsigned char)c);
      out += hex;
    }
  }
  return out;
}
