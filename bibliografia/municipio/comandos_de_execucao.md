comandos de instalação de dependencias
```
sudo apt update
sudo apt install build-essential pkg-config libtirpc-dev rpcbind
```

comando de compilação
```
make
```

comandos de inicio do rpcbind
```
sudo systemctl start rpcbind
#ou
sudo service rpcbind start
```

comando de checagem de funcionamento rpcbind
```
service rpcbind status
```

comandos de inicio dos processos
```
#Terminal 1 — Federação
./build/federacao

#Terminal 2 — Estado 0
./build/estado --id 0 --federacao 127.0.0.1:1701

#Terminal 3 — Estado 1
./build/estado --id 1 --federacao 127.0.0.1:1701
```