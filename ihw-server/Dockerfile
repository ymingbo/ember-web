FROM python:3.11-slim

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    IHW_ALLOWED_ORIGINS="*" \
    IHW_ADMIN_TOKEN="" \
    IHW_DATA_DIR=/data
WORKDIR /app
COPY requirements.txt ./
RUN python -m pip install --no-cache-dir -r requirements.txt
COPY docker_entrypoint.py web_server.py server.py node_state.py accounts.py station_mail.py forum.py external_web.py software.py zmodem.py index.html home.css ihw-title.jpg control.js admin.html admin.js ./
RUN install -d -o 10001 -g 10001 /data

EXPOSE 8765
HEALTHCHECK --interval=15s --timeout=4s --start-period=5s CMD ["python", "-c", "import urllib.request; urllib.request.urlopen('http://127.0.0.1:8765/status', timeout=3).close()"]
ENTRYPOINT ["python", "/app/docker_entrypoint.py", "--host", "0.0.0.0", "--port", "8765"]
