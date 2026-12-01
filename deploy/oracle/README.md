# Run the backend on an Oracle Cloud VM

Short version: Docker runs the Node backend and Caddy. Caddy serves HTTP (for ESP32 boards) and HTTPS (for the dashboard) on the same domain.

These steps assume the server code lives in `~/app` (the Backend folder). Ubuntu images on Oracle use the user `ubuntu`.

## 1. Install Docker on the VM

```bash
curl -fsSL https://get.docker.com | sudo sh
sudo usermod -aG docker $USER
```

Log out and back in so the group change applies.

## 2. Get a domain

Use a free DuckDNS name (for example `yourname.duckdns.org`). Point it at the VM's public IP. Reserve the public IP in Oracle so it does not change.

## 3. Open ports 80 and 443 in Oracle (security list)

In the Oracle console: Networking > Virtual Cloud Networks > your VCN > Security Lists > add ingress rules:

- Source CIDR `0.0.0.0/0`, TCP, destination port `80`
- Source CIDR `0.0.0.0/0`, TCP, destination port `443`

## 4. Open ports 80 and 443 on the VM firewall

Oracle's Ubuntu images block most ports with iptables by default. Run these on the VM:

```bash
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y iptables-persistent netfilter-persistent
sudo iptables -I INPUT 1 -p tcp -m multiport --dports 80,443 -j ACCEPT
sudo netfilter-persistent save
```

- The first command installs the tool that saves rules across reboots.
- The second command adds the rule at the top of the INPUT chain.
- The third command saves the rules to disk.

Check the rules with `sudo iptables -L INPUT -n --line-numbers`.

## 5. Copy the files to the VM

Put the code on the VM with git or a folder copy. Then copy the secrets by hand. Never commit them.

From your PC (PowerShell or Git Bash):

```bash
scp "Backend/.env" ubuntu@YOUR_VM_IP:~/app/.env
```

You do not need the Firebase `.json` file. The app reads the `FIREBASE_*` values from `.env`. Copy the json only if you remove those lines later.

On the VM, create the domain file:

```bash
cd ~/app/deploy/oracle
echo "DOMAIN=yourname.duckdns.org" > .env
```

## 6. Start everything

```bash
cd ~/app/deploy/oracle
docker compose up -d --build
```

## 7. Check the logs

```bash
docker compose logs -f backend   # look for "Firebase Admin initialized successfully"
docker compose logs -f caddy     # look for certificate messages, no errors
```

Press Ctrl+C to stop following the logs. The containers keep running.

## 8. Test

```bash
curl -i https://yourname.duckdns.org/info
curl -i http://yourname.duckdns.org/info
```

- The HTTPS call should return `200` and print `Arduino-888-SmartHome is running!`.
- The HTTP call to `/info` returns a `301` redirect to HTTPS. This is the app's rule: `/info` is not a board path, so the app sends it to HTTPS. It is expected.
- Boards use paths the app exempts from the redirect (for example `/api/v1/devices/heartbeat` and `/ws/stream`). Check one with `curl -i http://yourname.duckdns.org/api/v1/devices/heartbeat`. It must not return `301`. Any other status is fine.

## Updating later

```bash
cd ~/app
git pull
cd deploy/oracle
docker compose up -d --build
```

## Useful commands

- Stop everything: `docker compose down` (data in the Caddy volumes is kept)
- Restart backend only: `docker compose restart backend`

## Time-series DB (InfluxDB)

Sensor readings are also stored in InfluxDB (container `influxdb`). The
dashboard history endpoint `GET /api/v1/devices/:id/sensors/readings` reads
from it (response has `"source": "influxdb"`) and falls back to Firestore.

Add these to `deploy/oracle/.env` on the server before the first start
(never commit them):

```
INFLUX_TOKEN=<openssl rand -hex 32>
INFLUX_ADMIN_PASSWORD=<a strong password>
INFLUX_ORG=smarthome
INFLUX_BUCKET=sensors
```

They are only used on first start, to create the org, bucket (90 day
retention) and admin token. After that they live in the `influx_data` volume.

Open the InfluxDB web UI (Data Explorer, for screenshots) through SSH:

```
ssh -L 8086:localhost:8086 oracle
# then browse http://localhost:8086  (user: admin, password: INFLUX_ADMIN_PASSWORD)
```
